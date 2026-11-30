#include "AcousticAudioSubsystem.h"

#include "AcousticAudioSettings.h"
#include "AudioDevice.h"
#include "CollisionQueryParams.h"
#include "Components/AudioComponent.h"
#include "Components/BrushComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PhysicsVolume.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Sound/ReverbEffect.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundSubmix.h"
#include "SubmixEffects/AudioMixerSubmixEffectReverb.h"
#include "TimerManager.h"
#include "Misc/ScopeRWLock.h"
#include "UObject/UObjectIterator.h"
#include "WaterBodyActor.h"
#include "WaterBodyComponent.h"
#include "WaterSplineComponent.h"

DEFINE_LOG_CATEGORY_STATIC(LogAcousticAudio, Log, All);

namespace
{
    const FName AcousticReverbTag(TEXT("AcousticEnvironment"));
    const FName AcousticReflectionVoiceTag(TEXT("AcousticReflectionVoice"));
    constexpr float DefaultSpeedOfSoundAirCmPerSec = 34300.0f;
    constexpr float DefaultSpeedOfSoundLiquidCmPerSec = 148000.0f;
    constexpr float DefaultMaxEnvironmentRayCm = 6500.0f;
    constexpr int32 TotalProbeDirections = 26;
    constexpr int32 RaysPerTick = 9;
    constexpr float DefaultMaxAudibleSourceTraceCm = 20000.0f;
    constexpr float DefaultMinAudibleAmplitudeThreshold = 0.025f;
    constexpr double SourceDiscoverIntervalSec = 0.10;
    constexpr double SourceRetraceIntervalSec = 0.08;
    constexpr double ReflectionDispatchCooldownSec = 0.095;
    constexpr int32 MaxScheduledReflections = 12;

    float GetConfiguredAirSoundSpeedCmPerSec()
    {
        const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
        return Settings ? FMath::Max(1000.0f, Settings->AirSoundSpeedCmPerSec) : DefaultSpeedOfSoundAirCmPerSec;
    }

    float GetConfiguredLiquidSoundSpeedCmPerSec()
    {
        const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
        return Settings ? FMath::Max(1000.0f, Settings->LiquidSoundSpeedCmPerSec) : DefaultSpeedOfSoundLiquidCmPerSec;
    }

    float GetConfiguredMaxEnvironmentRayCm()
    {
        const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
        return Settings ? FMath::Max(500.0f, Settings->MaxEnvironmentRayCm) : DefaultMaxEnvironmentRayCm;
    }

    float GetConfiguredMaxAudibleSourceTraceCm()
    {
        const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
        return Settings ? FMath::Max(500.0f, Settings->MaxAudibleSourceTraceCm) : DefaultMaxAudibleSourceTraceCm;
    }

    struct FAcousticSubsystemReflectionBookkeeping
    {
        TSet<uint32> DispatchedSourceIds;
        TArray<FTimerHandle> ActiveReflectionTimers;
        double LastReflectionDispatchTime = -10.0;
        int32 ActiveScheduledCount = 0;
    };

    TMap<uint32, FAcousticSubsystemReflectionBookkeeping> GReflectionBookkeeping;

    struct FEarlyReflectionTap
    {
        FVector VirtualImageLocation = FVector::ZeroVector;
        FVector DirectionFromListener = FVector::ForwardVector;
        float DelaySeconds = 0.0f;
        float Gain = 0.0f;
        float CutoffHz = 3600.0f;
        float ReverbSend = 0.70f;
    };

    TArray<FVector> BuildProbeDirections()
    {
        TArray<FVector> Directions;
        Directions.Reserve(TotalProbeDirections);

        // Fibonacci sphere biased slightly upward so ceiling and open-sky ratios separate cleanly.
        const float GoldenAngle = PI * (3.0f - FMath::Sqrt(5.0f));
        for (int32 Index = 0; Index < TotalProbeDirections; ++Index)
        {
            const float T = (static_cast<float>(Index) + 0.5f) / static_cast<float>(TotalProbeDirections);
            const float Z = FMath::Lerp(-0.35f, 0.98f, T);
            const float RadiusXY = FMath::Sqrt(FMath::Max(0.0f, 1.0f - Z * Z));
            const float Theta = GoldenAngle * static_cast<float>(Index);
            Directions.Add(FVector(RadiusXY * FMath::Cos(Theta), RadiusXY * FMath::Sin(Theta), Z).GetSafeNormal());
        }
        return Directions;
    }

    FCollisionQueryParams BuildAcousticTraceParams(const TArray<const AActor*>& IgnoredActors, bool bReturnPhysicalMaterial = true)
    {
        FCollisionQueryParams Params(SCENE_QUERY_STAT(AcousticTrace), false);
        Params.bReturnPhysicalMaterial = bReturnPhysicalMaterial;
        for (const AActor* Actor : IgnoredActors)
        {
            if (IsValid(Actor))
            {
                Params.AddIgnoredActor(Actor);
            }
        }
        return Params;
    }

    bool IsLiquidPhysicalMaterial(const UPhysicalMaterial* PhysMat)
    {
        if (!PhysMat)
        {
            return false;
        }
        const FString MatName = PhysMat->GetName();
        return MatName.Contains(TEXT("Water"), ESearchCase::IgnoreCase) ||
            MatName.Contains(TEXT("Liquid"), ESearchCase::IgnoreCase);
    }

    bool IsPointInsidePolygonXY(const TArray<FVector2D>& Polygon, const FVector2D& PointXY)
    {
        const int32 Count = Polygon.Num();
        if (Count < 3)
        {
            return true;
        }
        bool bInside = false;
        for (int32 i = 0, j = Count - 1; i < Count; j = i++)
        {
            const FVector2D& A = Polygon[i];
            const FVector2D& B = Polygon[j];
            if ((A.Y > PointXY.Y) != (B.Y > PointXY.Y))
            {
                const double IntersectX = (B.X - A.X) * (PointXY.Y - A.Y) / (B.Y - A.Y) + A.X;
                if (PointXY.X < IntersectX)
                {
                    bInside = !bInside;
                }
            }
        }
        return bInside;
    }

    struct FAcousticWaterPhysicsVolEntry
    {
        TWeakObjectPtr<const APhysicsVolume> Volume;
        FBox Bounds = FBox(ForceInit);
    };

    struct FAcousticWaterBodyEntry
    {
        TWeakObjectPtr<const AWaterBody> WaterBody;
        FBox Bounds = FBox(ForceInit);
        float ConstantSurfaceZ = 0.0f;
        TArray<FVector2D> PolygonXY;
    };

    struct FAcousticWorldWaterSnapshot
    {
        double LastRefreshTimeSec = -100.0;
        int32 LastNonDefaultPhysicsVolumeCount = -1;
        bool bDirty = true;
        bool bHooksInstalled = false;
        TArray<FAcousticWaterPhysicsVolEntry> PhysicsVolumes;
        TArray<FAcousticWaterBodyEntry> WaterBodies;
    };

    FRWLock GAcousticWaterCacheLock;
    TMap<uint32, FAcousticWorldWaterSnapshot> GAcousticWaterCache;
    bool GAcousticWaterCleanupHooked = false;

    void RefreshAcousticWaterCache(const UWorld& World)
    {
        const uint32 WorldId = World.GetUniqueID();
        const double NowSec = FPlatformTime::Seconds();
        const int32 PhysVolCount = World.GetNonDefaultPhysicsVolumeCount();

        {
            FReadScopeLock ReadLock(GAcousticWaterCacheLock);
            if (const FAcousticWorldWaterSnapshot* Existing = GAcousticWaterCache.Find(WorldId))
            {
                const bool bAnyWater = !Existing->PhysicsVolumes.IsEmpty() || !Existing->WaterBodies.IsEmpty();
                const double IntervalSec = bAnyWater ? 0.35 : 1.5;
                if (!Existing->bDirty &&
                    Existing->LastNonDefaultPhysicsVolumeCount == PhysVolCount &&
                    (NowSec - Existing->LastRefreshTimeSec) < IntervalSec)
                {
                    return;
                }
            }
        }

        if (!IsInGameThread())
        {
            return;
        }

        TArray<FAcousticWaterPhysicsVolEntry> NewVolumes;
        if (PhysVolCount > 0)
        {
            for (TActorIterator<APhysicsVolume> It(&World); It; ++It)
            {
                const APhysicsVolume* Volume = *It;
                if (Volume && Volume->bWaterVolume)
                {
                    FAcousticWaterPhysicsVolEntry Entry;
                    Entry.Volume = Volume;
                    Entry.Bounds = Volume->GetBounds().GetBox();
                    NewVolumes.Add(MoveTemp(Entry));
                }
            }
        }

        TArray<FAcousticWaterBodyEntry> NewBodies;
        for (TActorIterator<AWaterBody> It(&World); It; ++It)
        {
            const AWaterBody* WaterBody = *It;
            const UWaterBodyComponent* Comp = WaterBody ? WaterBody->GetWaterBodyComponent() : nullptr;
            if (!Comp || !Comp->IsRegistered())
            {
                continue;
            }
            const FBox Bounds = Comp->Bounds.GetBox();
            if (!Bounds.IsValid)
            {
                continue;
            }
            FAcousticWaterBodyEntry Entry;
            Entry.WaterBody = WaterBody;
            Entry.Bounds = Bounds;
            Entry.ConstantSurfaceZ = Comp->GetConstantSurfaceZ();
            if (const UWaterSplineComponent* Spline = WaterBody->GetWaterSpline())
            {
                if (Spline->IsClosedLoop() && Spline->GetNumberOfSplinePoints() >= 3)
                {
                    TArray<FVector> PolyLine;
                    Spline->ConvertSplineToPolyLine(ESplineCoordinateSpace::World, 2500.0f, PolyLine);
                    const int32 RawCount = PolyLine.Num();
                    const int32 Count = RawCount > 1 && PolyLine[0].Equals(PolyLine.Last(), 1.0)
                        ? RawCount - 1
                        : RawCount;
                    Entry.PolygonXY.Reserve(Count);
                    for (int32 i = 0; i < Count; ++i)
                    {
                        Entry.PolygonXY.Add(FVector2D(PolyLine[i].X, PolyLine[i].Y));
                    }
                }
            }
            NewBodies.Add(MoveTemp(Entry));
        }

        FWriteScopeLock WriteLock(GAcousticWaterCacheLock);
        if (!GAcousticWaterCleanupHooked)
        {
            GAcousticWaterCleanupHooked = true;
            FWorldDelegates::OnWorldCleanup.AddLambda([](UWorld* CleanedWorld, bool, bool)
            {
                if (CleanedWorld)
                {
                    FWriteScopeLock CleanupLock(GAcousticWaterCacheLock);
                    GAcousticWaterCache.Remove(CleanedWorld->GetUniqueID());
                }
            });
        }
        FAcousticWorldWaterSnapshot& Snap = GAcousticWaterCache.FindOrAdd(WorldId);
        if (!Snap.bHooksInstalled)
        {
            Snap.bHooksInstalled = true;
            const_cast<UWorld&>(World).AddOnActorSpawnedHandler(
                FOnActorSpawned::FDelegate::CreateLambda([WorldId](AActor* Spawned)
                {
                    if (Spawned && (Spawned->IsA<AWaterBody>() || Spawned->IsA<APhysicsVolume>()))
                    {
                        FWriteScopeLock DirtyLock(GAcousticWaterCacheLock);
                        if (FAcousticWorldWaterSnapshot* Found = GAcousticWaterCache.Find(WorldId))
                        {
                            Found->bDirty = true;
                        }
                    }
                }));
        }
        Snap.LastRefreshTimeSec = NowSec;
        Snap.LastNonDefaultPhysicsVolumeCount = PhysVolCount;
        Snap.bDirty = false;
        Snap.PhysicsVolumes = MoveTemp(NewVolumes);
        Snap.WaterBodies = MoveTemp(NewBodies);
    }

    bool WorldHasCachedWater(const UWorld& World)
    {
        RefreshAcousticWaterCache(World);
        FReadScopeLock ReadLock(GAcousticWaterCacheLock);
        const FAcousticWorldWaterSnapshot* Snap = GAcousticWaterCache.Find(World.GetUniqueID());
        return Snap && (!Snap->PhysicsVolumes.IsEmpty() || !Snap->WaterBodies.IsEmpty());
    }

    bool EvaluateWaterBodySubmersionCached(
        const FAcousticWaterBodyEntry& Entry,
        const FVector& Point,
        float& OutSurfaceZ,
        float& OutImmersionDepthCm)
    {
        const AWaterBody* WaterBody = Entry.WaterBody.Get();
        const UWaterBodyComponent* Comp = WaterBody ? WaterBody->GetWaterBodyComponent() : nullptr;
        if (!Comp || !Comp->IsRegistered())
        {
            return false;
        }

        const FBox& Bounds = Entry.Bounds;
        if (!Bounds.IsValid ||
            Point.X < Bounds.Min.X - 32.0 || Point.X > Bounds.Max.X + 32.0 ||
            Point.Y < Bounds.Min.Y - 32.0 || Point.Y > Bounds.Max.Y + 32.0)
        {
            return false;
        }

        if (Entry.PolygonXY.Num() >= 3 && !IsPointInsidePolygonXY(Entry.PolygonXY, FVector2D(Point.X, Point.Y)))
        {
            return false;
        }

        const TValueOrError<FWaterBodyQueryResult, EWaterBodyQueryError> QueryResult =
            Comp->TryQueryWaterInfoClosestToWorldLocation(
                Point,
                EWaterBodyQueryFlags::ComputeLocation |
                EWaterBodyQueryFlags::ComputeDepth |
                EWaterBodyQueryFlags::ComputeImmersionDepth |
                EWaterBodyQueryFlags::IncludeWaves);

        if (!QueryResult.HasValue())
        {
            return false;
        }

        const FWaterBodyQueryResult& Query = QueryResult.GetValue();
        if (Query.IsInExclusionVolume() || !Query.IsInWater() || Query.GetImmersionDepth() <= 0.0f)
        {
            return false;
        }

        OutSurfaceZ = static_cast<float>(Query.GetWaterSurfaceLocation().Z);
        OutImmersionDepthCm = Query.GetImmersionDepth();
        const float MaxDepthCm = FMath::Max(Query.GetWaterSurfaceDepth(), 600.0f);
        return OutImmersionDepthCm <= MaxDepthCm + 250.0f;
    }

    bool IsPointInWaterVolume(const UWorld& World, const FVector& Point, float* OutSurfaceZ = nullptr, float* OutDepthCm = nullptr)
    {
        float DummySurfaceZ = 0.0f;
        float DummyDepth = 0.0f;
        const bool bSub = UAcousticAudioSubsystem::EvaluateWaterSubmersionAtPoint(
            World, Point,
            OutSurfaceZ ? *OutSurfaceZ : DummySurfaceZ,
            OutDepthCm ? *OutDepthCm : DummyDepth);
        return bSub;
    }

    /**
     * Measures exact 3D segment path lengths through water media and counts air<->water boundary crossings
     * via stratified sampling plus binary boundary localization along Start -> End.
     */
    void TraceWaterMediumIntervals(
        const UWorld& World,
        const FVector& Start,
        const FVector& End,
        float& OutLiquidPathCm,
        int32& OutInterfaces,
        bool& OutStartSubmerged,
        bool& OutEndSubmerged,
        float& OutEndDepthCm)
    {
        OutLiquidPathCm = 0.0f;
        OutInterfaces = 0;
        OutStartSubmerged = false;
        OutEndSubmerged = false;
        OutEndDepthCm = 0.0f;

        if (!WorldHasCachedWater(World))
        {
            return;
        }

        const float TotalDistanceCm = static_cast<float>((End - Start).Size());
        float StartSurfaceZ = 0.0f;
        float StartDepthCm = 0.0f;
        float EndSurfaceZ = 0.0f;
        OutStartSubmerged = IsPointInWaterVolume(World, Start, &StartSurfaceZ, &StartDepthCm);
        OutEndSubmerged = IsPointInWaterVolume(World, End, &EndSurfaceZ, &OutEndDepthCm);

        if (TotalDistanceCm <= 1.0f)
        {
            OutLiquidPathCm = (OutStartSubmerged || OutEndSubmerged) ? TotalDistanceCm : 0.0f;
            return;
        }

        // Fast endpoint short-circuit check first, plus interior stratified sampling for grazing/tunneling rays.
        const int32 NumSteps = FMath::Clamp(FMath::CeilToInt(TotalDistanceCm / 25.0f), 16, 48);
        bool bPrevSub = OutStartSubmerged;
        float PrevT = 0.0f;
        float AccumulatedWaterFrac = 0.0f;

        for (int32 Step = 1; Step <= NumSteps; ++Step)
        {
            const float CurrT = static_cast<float>(Step) / static_cast<float>(NumSteps);
            const bool bCurrSub = (Step == NumSteps)
                ? OutEndSubmerged
                : IsPointInWaterVolume(World, FMath::Lerp(Start, End, static_cast<double>(CurrT)));

            if (bCurrSub == bPrevSub)
            {
                if (bCurrSub)
                {
                    AccumulatedWaterFrac += (CurrT - PrevT);
                }
            }
            else
            {
                ++OutInterfaces;
                float Lo = PrevT;
                float Hi = CurrT;
                for (int32 Iter = 0; Iter < 5; ++Iter)
                {
                    const float Mid = 0.5f * (Lo + Hi);
                    const bool bMidSub = IsPointInWaterVolume(World, FMath::Lerp(Start, End, static_cast<double>(Mid)));
                    if (bMidSub == bPrevSub)
                    {
                        Lo = Mid;
                    }
                    else
                    {
                        Hi = Mid;
                    }
                }
                const float TransitionT = 0.5f * (Lo + Hi);
                AccumulatedWaterFrac += bPrevSub ? (TransitionT - PrevT) : (CurrT - TransitionT);
            }

            bPrevSub = bCurrSub;
            PrevT = CurrT;
        }

        OutLiquidPathCm = FMath::Clamp(TotalDistanceCm * AccumulatedWaterFrac, 0.0f, TotalDistanceCm);
    }

    bool IsBlockedByWorldGeometry(const UWorld& World, const FVector& Start, const FVector& End,
        const FCollisionQueryParams& Params)
    {
        TArray<FHitResult> Hits;
        if (!World.LineTraceMultiByChannel(Hits, Start, End, ECC_Visibility, Params))
        {
            return false;
        }
        for (const FHitResult& Hit : Hits)
        {
            if (!Hit.bBlockingHit)
            {
                continue;
            }
            const AActor* HitActor = Hit.GetActor();
            if (HitActor && HitActor->IsA<APawn>())
            {
                continue;
            }
            return true;
        }
        return false;
    }

    bool TraceFirstWorldGeometryHit(const UWorld& World, const FVector& Start, const FVector& End,
        const FCollisionQueryParams& Params, FHitResult& OutHit)
    {
        TArray<FHitResult> Hits;
        if (!World.LineTraceMultiByChannel(Hits, Start, End, ECC_Visibility, Params))
        {
            return false;
        }
        for (const FHitResult& Hit : Hits)
        {
            if (!Hit.bBlockingHit)
            {
                continue;
            }
            const AActor* HitActor = Hit.GetActor();
            if (HitActor && HitActor->IsA<APawn>())
            {
                continue;
            }
            OutHit = Hit;
            return true;
        }
        return false;
    }

    bool TraceAcousticSurfaceProbe(const UWorld& World, const FVector& Start, const FVector& End,
        const FCollisionQueryParams& Params, FHitResult& OutHit, bool& OutIsLiquid, float& OutRestitution, float& OutDensity)
    {
        FHitResult SolidHit;
        const bool bHitSolid = TraceFirstWorldGeometryHit(World, Start, End, Params, SolidHit);

        FHitResult WaterHit;
        bool bHitWater = false;
        RefreshAcousticWaterCache(World);
        {
            FReadScopeLock ReadLock(GAcousticWaterCacheLock);
            if (const FAcousticWorldWaterSnapshot* Snap = GAcousticWaterCache.Find(World.GetUniqueID()))
            {
                for (const FAcousticWaterPhysicsVolEntry& Entry : Snap->PhysicsVolumes)
                {
                    const APhysicsVolume* Volume = Entry.Volume.Get();
                    if (!Volume || !Volume->bWaterVolume)
                    {
                        continue;
                    }
                    if (UBrushComponent* Brush = Volume->GetBrushComponent())
                    {
                        FHitResult CandidateHit;
                        if (Brush->LineTraceComponent(CandidateHit, Start, End, Params))
                        {
                            if (!bHitWater || CandidateHit.Distance < WaterHit.Distance)
                            {
                                WaterHit = CandidateHit;
                                bHitWater = true;
                            }
                        }
                    }
                }
                const double Dz = End.Z - Start.Z;
                if (FMath::Abs(Dz) > KINDA_SMALL_NUMBER)
                {
                    for (const FAcousticWaterBodyEntry& Entry : Snap->WaterBodies)
                    {
                        const double T = (static_cast<double>(Entry.ConstantSurfaceZ) - Start.Z) / Dz;
                        if (T > 0.0 && T <= 1.0)
                        {
                            const FVector IntersectPt = FMath::Lerp(Start, End, T);
                            float QuerySurfaceZ = Entry.ConstantSurfaceZ;
                            float DummyDepth = 0.0f;
                            if (EvaluateWaterBodySubmersionCached(Entry, IntersectPt - FVector(0.0, 0.0, 2.0), QuerySurfaceZ, DummyDepth))
                            {
                                FHitResult CandidateHit;
                                CandidateHit.ImpactPoint = FVector(IntersectPt.X, IntersectPt.Y, QuerySurfaceZ);
                                CandidateHit.Location = CandidateHit.ImpactPoint;
                                CandidateHit.ImpactNormal = FVector::UpVector;
                                CandidateHit.Normal = FVector::UpVector;
                                CandidateHit.Distance = static_cast<float>((CandidateHit.ImpactPoint - Start).Size());
                                if (!bHitWater || CandidateHit.Distance < WaterHit.Distance)
                                {
                                    WaterHit = CandidateHit;
                                    bHitWater = true;
                                }
                            }
                        }
                    }
                }
            }
        }

        if (!bHitSolid && !bHitWater)
        {
            OutIsLiquid = false;
            OutRestitution = 0.25f;
            OutDensity = 2.4f;
            return false;
        }

        const bool bChooseWater = bHitWater && (!bHitSolid || WaterHit.Distance <= SolidHit.Distance);
        OutHit = bChooseWater ? WaterHit : SolidHit;

        const UPhysicalMaterial* PhysMat = OutHit.PhysMaterial.Get();
        const EPhysicalSurface SurfaceType = UGameplayStatics::GetSurfaceType(OutHit);
        OutIsLiquid = bChooseWater || IsLiquidPhysicalMaterial(PhysMat) ||
            (SurfaceType != SurfaceType_Default && PhysMat && PhysMat->Density <= 1.15f && PhysMat->Friction <= 0.15f);
        OutRestitution = PhysMat ? FMath::Clamp(PhysMat->Restitution, 0.0f, 1.0f) : 0.25f;
        OutDensity = PhysMat ? FMath::Max(0.1f, PhysMat->Density) : (OutIsLiquid ? 1.0f : 2.4f);
        return true;
    }

    void TraceWorldSegmentTransmission(
        const UWorld& World,
        const FVector& Start,
        const FVector& End,
        const FCollisionQueryParams& Params,
        float& OutTransmissionGain,
        float& OutLowPassCutoffHz,
        int32& OutSolidBarrierCount,
        float& OutLiquidPathCm,
        int32& OutAirLiquidInterfaceCount,
        bool bForceListenerSubmerged = false)
    {
        const float TotalDistanceCm = static_cast<float>((End - Start).Size());
        if (TotalDistanceCm <= 1.0f)
        {
            float DummySurfaceZ = 0.0f;
            float EndDepth = 0.0f;
            const bool bSub = bForceListenerSubmerged ||
                UAcousticAudioSubsystem::EvaluateWaterSubmersionAtPoint(World, End, DummySurfaceZ, EndDepth);
            OutSolidBarrierCount = 0;
            OutLiquidPathCm = bSub ? TotalDistanceCm : 0.0f;
            OutAirLiquidInterfaceCount = 0;
            UAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
                TotalDistanceCm, 0.0f, 2.4f, 0, OutLiquidPathCm, 0,
                OutTransmissionGain, OutLowPassCutoffHz, bSub ? FMath::Max(EndDepth, 18.0f) : 0.0f);
            return;
        }

        // Pair forward (Start->End) and reverse (End->Start) hits on non-pawn primitives for barrier thickness.
        TArray<FHitResult> ForwardHits;
        TArray<FHitResult> ReverseHits;
        World.LineTraceMultiByChannel(ForwardHits, Start, End, ECC_Visibility, Params);
        World.LineTraceMultiByChannel(ReverseHits, End, Start, ECC_Visibility, Params);

        TMap<const UPrimitiveComponent*, FVector> ExitPoints;
        for (const FHitResult& Hit : ReverseHits)
        {
            if (!Hit.bBlockingHit)
            {
                continue;
            }
            const AActor* HitActor = Hit.GetActor();
            if (HitActor && HitActor->IsA<APawn>())
            {
                continue;
            }
            if (const UPrimitiveComponent* Comp = Hit.GetComponent())
            {
                if (!ExitPoints.Contains(Comp))
                {
                    ExitPoints.Add(Comp, Hit.ImpactPoint);
                }
            }
        }

        float SolidThicknessCm = 0.0f;
        float WeightedDensitySum = 0.0f;
        float LiquidGeometryThicknessCm = 0.0f;
        int32 SolidBarriers = 0;
        int32 LiquidGeometryInterfaces = 0;
        TSet<const UPrimitiveComponent*> SeenComponents;

        for (const FHitResult& Hit : ForwardHits)
        {
            if (!Hit.bBlockingHit)
            {
                continue;
            }
            const AActor* HitActor = Hit.GetActor();
            if (HitActor && HitActor->IsA<APawn>())
            {
                continue;
            }
            const UPrimitiveComponent* Comp = Hit.GetComponent();
            if (!Comp || SeenComponents.Contains(Comp))
            {
                continue;
            }
            SeenComponents.Add(Comp);

            float BarrierThickness = 30.0f;
            if (const FVector* ExitPt = ExitPoints.Find(Comp))
            {
                BarrierThickness = FMath::Max(4.0f, static_cast<float>((*ExitPt - Hit.ImpactPoint).Size()));
            }
            else if (const FBoxSphereBounds Bounds = Comp->Bounds; Bounds.BoxExtent.GetMin() > 1.0)
            {
                BarrierThickness = FMath::Clamp(static_cast<float>(Bounds.BoxExtent.GetMin() * 2.0), 4.0f, TotalDistanceCm);
            }

            const UPhysicalMaterial* PhysMat = Hit.PhysMaterial.Get();
            const EPhysicalSurface SurfaceType = UGameplayStatics::GetSurfaceType(Hit);
            const bool bHitIsLiquid = IsLiquidPhysicalMaterial(PhysMat) ||
                (SurfaceType != SurfaceType_Default && PhysMat && PhysMat->Density <= 1.15f && PhysMat->Friction <= 0.15f);

            if (bHitIsLiquid)
            {
                LiquidGeometryThicknessCm += BarrierThickness;
                LiquidGeometryInterfaces += 2;
            }
            else
            {
                const bool bIsEngineDefaultPhysMat = !PhysMat || PhysMat->GetFName() == TEXT("DefaultPhysicalMaterial");
                const float Density = bIsEngineDefaultPhysMat ? 2.2f : FMath::Max(0.25f, PhysMat->Density);
                SolidThicknessCm += BarrierThickness;
                WeightedDensitySum += Density * BarrierThickness;
                ++SolidBarriers;
            }
        }

        float VolumeLiquidCm = 0.0f;
        int32 VolumeInterfaces = 0;
        bool bStartSubmerged = false;
        bool bEndSubmerged = false;
        float EndDepthCm = 0.0f;
        TraceWaterMediumIntervals(
            World, Start, End, VolumeLiquidCm, VolumeInterfaces,
            bStartSubmerged, bEndSubmerged, EndDepthCm);

        if (bForceListenerSubmerged && !bEndSubmerged)
        {
            bEndSubmerged = true;
            EndDepthCm = FMath::Max(EndDepthCm, 22.0f);
            if (!bStartSubmerged && VolumeInterfaces == 0)
            {
                VolumeInterfaces = 1;
                VolumeLiquidCm = FMath::Max(VolumeLiquidCm, EndDepthCm);
            }
            else if (bStartSubmerged && VolumeLiquidCm < 1.0f)
            {
                VolumeLiquidCm = TotalDistanceCm;
            }
        }

        const float AverageSolidDensity = SolidThicknessCm > KINDA_SMALL_NUMBER
            ? WeightedDensitySum / SolidThicknessCm
            : 2.4f;
        OutSolidBarrierCount = SolidBarriers;
        OutLiquidPathCm = FMath::Min(TotalDistanceCm, VolumeLiquidCm + LiquidGeometryThicknessCm);
        OutAirLiquidInterfaceCount = VolumeInterfaces + LiquidGeometryInterfaces;

        UAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
            TotalDistanceCm,
            SolidThicknessCm,
            AverageSolidDensity,
            SolidBarriers,
            OutLiquidPathCm,
            OutAirLiquidInterfaceCount,
            OutTransmissionGain,
            OutLowPassCutoffHz,
            bEndSubmerged ? FMath::Max(EndDepthCm, 18.0f) : 0.0f);
    }

    void EvaluateAirDetourPaths(
        const UWorld& World,
        const FVector& SourceTraceOrigin,
        const FVector& ListenerLocation,
        const FCollisionQueryParams& Params,
        float DirectDistanceCm,
        bool& OutHasOpenAirPath,
        float& OutOpenPathFraction,
        float& OutBestDetourRatio,
        float& OutBestDetourLiquidCm,
        int32& OutBestDetourInterfaces)
    {
        const FVector Delta = ListenerLocation - SourceTraceOrigin;
        const FVector Forward = Delta.GetSafeNormal();
        FVector Side = FVector::CrossProduct(Forward, FVector::UpVector).GetSafeNormal();
        if (Side.IsNearlyZero())
        {
            Side = FVector::RightVector;
        }
        const FVector Up = FVector::CrossProduct(Side, Forward).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);

        const FVector QuarterPt = FMath::Lerp(SourceTraceOrigin, ListenerLocation, 0.25);
        const FVector MidPt = FMath::Lerp(SourceTraceOrigin, ListenerLocation, 0.50);
        const FVector ThreeQuarterPt = FMath::Lerp(SourceTraceOrigin, ListenerLocation, 0.75);

        TArray<FVector, TInlineAllocator<24>> SingleHopProbes;
        for (const float LateralCm : { 75.0f, -75.0f, 160.0f, -160.0f, 280.0f, -280.0f, 420.0f, -420.0f })
        {
            SingleHopProbes.Add(MidPt + Side * LateralCm);
        }
        for (const float LateralCm : { 160.0f, -160.0f, 320.0f, -320.0f })
        {
            SingleHopProbes.Add(QuarterPt + Side * LateralCm);
            SingleHopProbes.Add(ThreeQuarterPt + Side * LateralCm);
        }
        for (const float VerticalCm : { 75.0f, 160.0f, 280.0f })
        {
            SingleHopProbes.Add(MidPt + Up * VerticalCm);
        }
        SingleHopProbes.Add(MidPt + Side * 180.0 + Up * 160.0);
        SingleHopProbes.Add(MidPt - Side * 180.0 + Up * 160.0);
        SingleHopProbes.Add(MidPt + Side * 320.0 + Up * 240.0);
        SingleHopProbes.Add(MidPt - Side * 320.0 + Up * 240.0);

        int32 ClearPaths = 0;
        const float SafeDirectCm = FMath::Max(25.0f, DirectDistanceCm);
        float BestDetourLengthCm = MAX_flt;
        OutBestDetourLiquidCm = 0.0f;
        OutBestDetourInterfaces = 0;

        auto ConsiderCandidate = [&](const TArrayView<const FVector> Waypoints)
        {
            float TotalLenCm = 0.0f;
            float TotalLiquidCm = 0.0f;
            int32 TotalInterfaces = 0;
            for (int32 i = 0; i + 1 < Waypoints.Num(); ++i)
            {
                const FVector& A = Waypoints[i];
                const FVector& B = Waypoints[i + 1];
                if (IsBlockedByWorldGeometry(World, A, B, Params))
                {
                    return;
                }
                TotalLenCm += static_cast<float>((B - A).Size());
                float SegLiq = 0.0f;
                int32 SegIf = 0;
                bool bDummyStart = false, bDummyEnd = false;
                float DummyDepth = 0.0f;
                TraceWaterMediumIntervals(World, A, B, SegLiq, SegIf, bDummyStart, bDummyEnd, DummyDepth);
                TotalLiquidCm += SegLiq;
                TotalInterfaces += SegIf;
            }
            ++ClearPaths;
            if (TotalLenCm < BestDetourLengthCm)
            {
                BestDetourLengthCm = TotalLenCm;
                OutBestDetourLiquidCm = TotalLiquidCm;
                OutBestDetourInterfaces = TotalInterfaces;
            }
        };

        for (const FVector& Probe : SingleHopProbes)
        {
            const FVector Waypoints[3] = { SourceTraceOrigin, Probe, ListenerLocation };
            ConsiderCandidate(Waypoints);
        }

        // Check two-hop doorway/corridor air paths around elongated off-center obstacles.
        const FVector TwoHopOffsets[6] = {
            Side * 180.0,
            -Side * 180.0,
            Side * 320.0,
            -Side * 320.0,
            Up * 180.0,
            Up * 300.0,
        };
        for (const FVector& Offset : TwoHopOffsets)
        {
            const FVector P1 = SourceTraceOrigin + Offset;
            const FVector P2 = ListenerLocation + Offset;
            const FVector Waypoints[4] = { SourceTraceOrigin, P1, P2, ListenerLocation };
            ConsiderCandidate(Waypoints);
        }

        OutHasOpenAirPath = ClearPaths > 0;
        OutOpenPathFraction = FMath::Clamp(static_cast<float>(ClearPaths) / 8.0f, 0.0f, 1.0f);
        OutBestDetourRatio = OutHasOpenAirPath
            ? FMath::Max(1.0f, BestDetourLengthCm / SafeDirectCm)
            : 4.0f;
    }

    TArray<FEarlyReflectionTap> BuildEarlyReflectionTaps(
        const UWorld& World,
        const FVector& SourceLocation,
        const FVector& ListenerLocation,
        const FAcousticEnvironmentState& Environment,
        const FCollisionQueryParams& Params,
        bool bListenerSubmerged)
    {
        TArray<FEarlyReflectionTap> ResultTaps;
        float SourceWaterZ = 0.0f;
        float SourceWaterDepth = 0.0f;
        const bool bSourceInWater = IsPointInWaterVolume(World, SourceLocation, &SourceWaterZ, &SourceWaterDepth);
        const float SafeOriginLiftCm = bSourceInWater
            ? FMath::Min(6.0f, FMath::Max(0.0f, SourceWaterDepth - 2.0f))
            : 12.0f;
        const FVector SourceOrigin = SourceLocation + FVector(0.0, 0.0, SafeOriginLiftCm);
        const bool bSubmerged = bListenerSubmerged || IsPointInWaterVolume(World, ListenerLocation) || bSourceInWater;
        if (Environment.EnclosureRatio < 0.20f && !bSubmerged)
        {
            return ResultTaps;
        }

        const float MaxRayCm = GetConfiguredMaxEnvironmentRayCm();
        const float DirectDistCm = FMath::Max(30.0f, static_cast<float>((ListenerLocation - SourceOrigin).Size()));

        TArray<FVector> ProbeDirs;
        ProbeDirs.Reserve(14);
        const float GoldenAngle = PI * (3.0f - FMath::Sqrt(5.0f));
        for (int32 Index = 0; Index < 14; ++Index)
        {
            const float T = (static_cast<float>(Index) + 0.5f) / 14.0f;
            const float Z = FMath::Lerp(-0.55f, 0.92f, T);
            const float RadiusXY = FMath::Sqrt(FMath::Max(0.0f, 1.0f - Z * Z));
            const float Theta = GoldenAngle * static_cast<float>(Index);
            ProbeDirs.Add(FVector(RadiusXY * FMath::Cos(Theta), RadiusXY * FMath::Sin(Theta), Z).GetSafeNormal());
        }

        TArray<FEarlyReflectionTap> Candidates;
        Candidates.Reserve(ProbeDirs.Num());
        for (const FVector& Dir : ProbeDirs)
        {
            FHitResult Hit;
            bool bIsLiquid = false;
            float Restitution = 0.25f;
            float Density = 2.4f;
            if (!TraceAcousticSurfaceProbe(World, SourceOrigin, SourceOrigin + Dir * MaxRayCm, Params, Hit, bIsLiquid, Restitution, Density))
            {
                continue;
            }
            if (Hit.Distance < 65.0f)
            {
                continue;
            }

            const FVector ReflectionStart = Hit.ImpactPoint + Hit.ImpactNormal * 6.0;
            const float HitToListenerCm = static_cast<float>((ListenerLocation - ReflectionStart).Size());
            float DelaySeconds = 0.0f;
            float SurfaceGain = 0.0f;
            float SurfaceCutoffHz = 3600.0f;
            UAcousticAudioSubsystem::EvaluateSurfaceReflectionResponse(
                bIsLiquid, bSubmerged, Restitution, Density,
                Hit.Distance, HitToListenerCm, DirectDistCm,
                DelaySeconds, SurfaceGain, SurfaceCutoffHz);

            if (DelaySeconds < 0.016f || DelaySeconds > 0.300f)
            {
                continue;
            }

            // Evaluate medium and solid/liquid barrier obstruction along ReflectionStart -> ListenerLocation.
            float ReturnGain = 1.0f;
            float ReturnCutoffHz = 20000.0f;
            int32 ReturnBarriers = 0;
            float ReturnLiquidCm = 0.0f;
            int32 ReturnInterfaces = 0;
            TraceWorldSegmentTransmission(
                World, ReflectionStart, ListenerLocation, Params,
                ReturnGain, ReturnCutoffHz, ReturnBarriers, ReturnLiquidCm, ReturnInterfaces, bSubmerged);

            const float OutboundMediumLoss = bSubmerged
                ? FMath::Exp(-0.0018f * Hit.Distance)
                : FMath::Exp(-5.75e-6f * Hit.Distance);

            const float EffectiveGain = SurfaceGain * ReturnGain * OutboundMediumLoss;
            if (EffectiveGain < 0.025f)
            {
                continue;
            }

            const FVector DirFromListener = (ReflectionStart - ListenerLocation).GetSafeNormal();
            if (DirFromListener.IsNearlyZero())
            {
                continue;
            }

            const float TotalPathCm = Hit.Distance + HitToListenerCm;
            FEarlyReflectionTap Tap;
            Tap.DirectionFromListener = DirFromListener;
            Tap.VirtualImageLocation = ListenerLocation + DirFromListener * FMath::Clamp(TotalPathCm * 0.45f, 150.0f, 1400.0f);
            Tap.DelaySeconds = DelaySeconds;
            Tap.Gain = FMath::Clamp(EffectiveGain, 0.03f, 0.42f);
            Tap.CutoffHz = FMath::Min(SurfaceCutoffHz, ReturnCutoffHz);
            Tap.ReverbSend = FMath::Clamp((0.40f + Environment.EnclosureRatio * 0.45f) * (bIsLiquid ? 1.15f : 0.92f), 0.35f, 0.98f);
            Candidates.Add(Tap);
        }

        Candidates.Sort([](const FEarlyReflectionTap& A, const FEarlyReflectionTap& B)
        {
            return A.DelaySeconds < B.DelaySeconds;
        });

        for (const FEarlyReflectionTap& Candidate : Candidates)
        {
            bool bDistinct = true;
            for (const FEarlyReflectionTap& Accepted : ResultTaps)
            {
                const float TimeDelta = FMath::Abs(Candidate.DelaySeconds - Accepted.DelaySeconds);
                const float CosAngle = FVector::DotProduct(Candidate.DirectionFromListener, Accepted.DirectionFromListener);
                if (TimeDelta < 0.012f || (CosAngle > 0.766f && TimeDelta < 0.028f))
                {
                    bDistinct = false;
                    break;
                }
            }
            if (bDistinct)
            {
                ResultTaps.Add(Candidate);
                if (ResultTaps.Num() >= 4)
                {
                    break;
                }
            }
        }
        return ResultTaps;
    }
}

bool UAcousticAudioSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
    if (IsRunningDedicatedServer())
    {
        return false;
    }
    const UWorld* World = Cast<UWorld>(Outer);
    return World && (World->IsGameWorld() || World->WorldType == EWorldType::PIE);
}

void UAcousticAudioSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);

    ProbeDirections = BuildProbeDirections();
    ProbeSamples.SetNum(ProbeDirections.Num());
    ProbeCursor = 0;

    if (IConsoleVariable* AsyncOcclusionCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("au.UseAsyncOcclusionTraces")))
    {
        AsyncOcclusionCVar->Set(1, ECVF_SetByCode);
    }

    EnsureAcousticAssetsLoaded();
}

void UAcousticAudioSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);

    if (InWorld.GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer())
    {
        return;
    }

    EnsureAcousticAssetsLoaded();
    TargetEnvironment = EvaluateEnvironmentFromRayMetrics(0.15f, 0.0f, 2200.0f);
    CurrentEnvironment = TargetEnvironment;
    ApplyEnvironmentToAudioSystem(1.0f);
}

void UAcousticAudioSubsystem::Deinitialize()
{
    if (bReverbActivated)
    {
        if (const UWorld* World = GetWorld())
        {
            if (FAudioDeviceHandle AudioDevice = World->GetAudioDevice())
            {
                AudioDevice->DeactivateReverbEffect(AcousticReverbTag);
            }
        }
        bReverbActivated = false;
    }

    if (APlayerController* PC = ActiveListenerPC.Get())
    {
        PC->ClearAudioListenerOverride();
        PC->ClearAudioListenerAttenuationOverride();
    }
    ActiveListenerPC.Reset();

    if (ReverbPresetAsset && bHasSavedReverbSettings &&
        SavedReverbSettingsSnapshot.Num() == sizeof(FSubmixEffectReverbSettings))
    {
        FSubmixEffectReverbSettings Restored;
        FMemory::Memcpy(&Restored, SavedReverbSettingsSnapshot.GetData(), sizeof(FSubmixEffectReverbSettings));
        ReverbPresetAsset->Settings = Restored;
        ReverbPresetAsset->SetSettings(Restored);
        bHasSavedReverbSettings = false;
    }

    if (FAcousticSubsystemReflectionBookkeeping* Bookkeeping = GReflectionBookkeeping.Find(GetUniqueID()))
    {
        if (UWorld* World = GetWorld())
        {
            FTimerManager& TimerManager = World->GetTimerManager();
            for (FTimerHandle& Handle : Bookkeeping->ActiveReflectionTimers)
            {
                TimerManager.ClearTimer(Handle);
            }
        }
        GReflectionBookkeeping.Remove(GetUniqueID());
    }

    TrackedAudio.Reset();
    KnownComponentVolumes.Reset();
    ProbeSamples.Reset();
    Super::Deinitialize();
}

TStatId UAcousticAudioSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UAcousticAudioSubsystem, STATGROUP_Tickables);
}

void UAcousticAudioSubsystem::ConfigureAcousticAttenuationSettings(
    FSoundAttenuationSettings& InOutSettings,
    USoundSubmixBase* ReverbSubmix)
{
    InOutSettings.bAttenuate = true;
    // Use continuous Inverse-distance spherical spreading (100 / SurfaceDist) with zero distance cliff.
    InOutSettings.DistanceAlgorithm = EAttenuationDistanceModel::Inverse;
    InOutSettings.AttenuationShape = EAttenuationShape::Sphere;
    InOutSettings.AttenuationShapeExtents = FVector(50.0, 0.0, 0.0);
    InOutSettings.FalloffDistance = 5000.0f;

    InOutSettings.bSpatialize = true;
    InOutSettings.SpatializationAlgorithm = ESoundSpatializationAlgorithm::SPATIALIZATION_HRTF;
    InOutSettings.BinauralRadius = 3500.0f;
    InOutSettings.NonSpatializedRadiusStart = 35.0f;
    InOutSettings.NonSpatializedRadiusEnd = 10.0f;
    InOutSettings.StereoSpread = 20.0f;
    InOutSettings.bApplyNormalizationToStereoSounds = true;

    InOutSettings.bAttenuateWithLPF = true;
    InOutSettings.AbsorptionMethod = EAirAbsorptionMethod::Linear;
    InOutSettings.LPFRadiusMin = 300.0f;
    InOutSettings.LPFRadiusMax = 10000.0f;
    InOutSettings.LPFFrequencyAtMin = 20000.0f;
    InOutSettings.LPFFrequencyAtMax = 4330.0f;
    InOutSettings.bEnableLogFrequencyScaling = true;

    // UAcousticAudioSubsystem evaluates multi-barrier Mass Law, Maekawa diffraction, and mixed water/air paths directly;
    // disabling UE5's coarse single-ray occlusion avoids double-attenuating walls on top of physical transmission.
    InOutSettings.bEnableOcclusion = false;
    InOutSettings.OcclusionTraceChannel = ECC_Visibility;
    InOutSettings.OcclusionLowPassFilterFrequency = 1050.0f;
    InOutSettings.OcclusionVolumeAttenuation = 0.25f;
    InOutSettings.OcclusionInterpolationTime = 0.10f;

    InOutSettings.bEnableListenerFocus = true;
    InOutSettings.bEnableFocusInterpolation = true;
    InOutSettings.FocusAzimuth = 40.0f;
    InOutSettings.NonFocusAzimuth = 125.0f;
    InOutSettings.FocusVolumeAttenuation = 1.0f;
    InOutSettings.NonFocusVolumeAttenuation = 0.72f;
    InOutSettings.FocusAttackInterpSpeed = 10.0f;
    InOutSettings.FocusReleaseInterpSpeed = 5.0f;

    InOutSettings.bEnableReverbSend = true;
    InOutSettings.ReverbSendMethod = EReverbSendMethod::Linear;
    InOutSettings.ReverbDistanceMin = 150.0f;
    InOutSettings.ReverbDistanceMax = 4500.0f;
    InOutSettings.ReverbWetLevelMin = 0.14f;
    InOutSettings.ReverbWetLevelMax = 0.88f;

    if (ReverbSubmix)
    {
        InOutSettings.bEnableSubmixSends = true;
        InOutSettings.SubmixSendSettings.Empty(1);
        InOutSettings.SubmixSendSettings.AddUninitialized(1);
        FAttenuationSubmixSendSettings* Send = InOutSettings.SubmixSendSettings.GetData();
        FAttenuationSubmixSendSettings::StaticStruct()->InitializeStruct(Send, 1);
        Send->SoundSubmix = ReverbSubmix;
        Send->SendLevelControlMethod = ESendLevelControlMethod::Linear;
        Send->MinSendLevel = 0.14f;
        Send->MaxSendLevel = 0.88f;
        Send->MinSendDistance = 150.0f;
        Send->MaxSendDistance = 4500.0f;
    }
}

FAcousticEnvironmentState UAcousticAudioSubsystem::EvaluateEnvironmentFromRayMetrics(
    float EnclosureRatio,
    float CeilingEnclosureRatio,
    float MeanFreePathCm)
{
    FAcousticEnvironmentState State;
    const float MaxRayCm = GetConfiguredMaxEnvironmentRayCm();
    const float AirSpeedCmPerSec = GetConfiguredAirSoundSpeedCmPerSec();
    const float ClampedEnclosure = FMath::Clamp(EnclosureRatio, 0.0f, 1.0f);
    const float ClampedCeiling = FMath::Clamp(CeilingEnclosureRatio, 0.0f, 1.0f);
    const float ClampedPath = FMath::Clamp(MeanFreePathCm, 120.0f, MaxRayCm);

    State.EnclosureRatio = ClampedEnclosure;
    State.CeilingEnclosureRatio = ClampedCeiling;
    State.MeanFreePathCm = ClampedPath;

    const float EffectiveEnclosure = FMath::Clamp(ClampedEnclosure * 0.65f + ClampedCeiling * 0.35f, 0.0f, 1.0f);
    const float SizeNormalized = FMath::GetMappedRangeValueClamped(FVector2D(220.0f, 3400.0f), FVector2D(0.0f, 1.0f), ClampedPath);

    const float RoundTripDelaySeconds = (2.0f * ClampedPath) / AirSpeedCmPerSec;
    State.DecayTimeSeconds = FMath::Clamp(0.35f + EffectiveEnclosure * (0.45f + 3.15f * SizeNormalized), 0.35f, 3.80f);
    State.ReflectionsDelay = FMath::Clamp(RoundTripDelaySeconds * FMath::Lerp(0.55f, 1.0f, EffectiveEnclosure), 0.005f, 0.24f);
    State.LateDelay = FMath::Clamp(0.014f + 0.078f * SizeNormalized, 0.012f, 0.10f);
    State.ReflectionsGain = FMath::Clamp(0.06f + EffectiveEnclosure * FMath::Lerp(0.84f, 0.54f, SizeNormalized), 0.06f, 1.25f);
    State.LateGain = FMath::Clamp(0.10f + EffectiveEnclosure * FMath::Lerp(0.45f, 1.65f, SizeNormalized), 0.10f, 1.85f);
    State.WetLevel = FMath::Clamp(0.07f + EffectiveEnclosure * FMath::Lerp(0.24f, 0.60f, SizeNormalized), 0.07f, 0.68f);
    State.Diffusion = FMath::Clamp(0.36f + EffectiveEnclosure * 0.50f, 0.35f, 0.90f);
    State.Density = FMath::Clamp(0.36f + EffectiveEnclosure * 0.50f, 0.35f, 0.88f);
    State.GainHF = FMath::Clamp(FMath::Lerp(0.76f, 0.32f, EffectiveEnclosure * SizeNormalized), 0.24f, 0.85f);
    return State;
}

void UAcousticAudioSubsystem::EvaluateSurfaceReflectionResponse(
    bool bIsLiquidSurface,
    bool bSubmergedInLiquid,
    float Restitution,
    float MaterialDensity,
    float SourceToHitCm,
    float HitToListenerCm,
    float DirectDistanceCm,
    float& OutDelaySeconds,
    float& OutReflectionGain,
    float& OutLowPassCutoffHz)
{
    const float TotalReflectedPathCm = FMath::Max(0.0f, SourceToHitCm) + FMath::Max(0.0f, HitToListenerCm);
    const float SafeDirectCm = FMath::Max(25.0f, DirectDistanceCm);
    const float ExtraPathCm = FMath::Max(0.0f, TotalReflectedPathCm - SafeDirectCm);
    const float SoundSpeedCmPerSec = bSubmergedInLiquid
        ? GetConfiguredLiquidSoundSpeedCmPerSec()
        : GetConfiguredAirSoundSpeedCmPerSec();
    OutDelaySeconds = ExtraPathCm / SoundSpeedCmPerSec;

    const float GeometricSpread = (SafeDirectCm + 180.0f) / (TotalReflectedPathCm + 180.0f);
    if (bSubmergedInLiquid)
    {
        OutReflectionGain = FMath::Clamp(GeometricSpread * 0.22f, 0.05f, 0.20f);
        OutLowPassCutoffHz = FMath::Clamp(290.0f - (TotalReflectedPathCm * 0.025f), 180.0f, 280.0f);
    }
    else if (bIsLiquidSurface)
    {
        OutReflectionGain = FMath::Clamp(GeometricSpread * 0.48f, 0.12f, 0.38f);
        OutLowPassCutoffHz = FMath::Clamp(7600.0f - (TotalReflectedPathCm * 0.38f), 2600.0f, 7200.0f);
    }
    else
    {
        const float ClampedRestitution = FMath::Clamp(Restitution, 0.0f, 1.0f);
        const float DensityFactor = FMath::Clamp((MaterialDensity - 0.5f) * 0.12f, 0.0f, 0.16f);
        const float SolidReflectivity = FMath::Clamp(0.32f + ClampedRestitution * 0.14f + DensityFactor, 0.28f, 0.44f);
        OutReflectionGain = FMath::Clamp(GeometricSpread * SolidReflectivity, 0.08f, 0.32f);
        const float MaterialBrightness = FMath::Lerp(2800.0f, 4800.0f, ClampedRestitution);
        OutLowPassCutoffHz = FMath::Clamp(MaterialBrightness - (TotalReflectedPathCm * 0.42f), 1400.0f, 4800.0f);
    }
}

void UAcousticAudioSubsystem::EvaluateSegmentTransmissionPhysics(
    float TotalDistanceCm,
    float SolidThicknessCm,
    float SolidAverageDensity,
    int32 SolidBarrierCount,
    float LiquidPathCm,
    int32 AirLiquidInterfaceCount,
    float& OutTransmissionGain,
    float& OutLowPassCutoffHz,
    float SubmergedListenerDepthCm)
{
    const float SafeDistCm = FMath::Max(0.0f, TotalDistanceCm);
    const float ClampedLiquidCm = FMath::Clamp(LiquidPathCm, 0.0f, SafeDistCm);
    const float AirDistCm = FMath::Max(0.0f, SafeDistCm - ClampedLiquidCm);

    // ISO 9613-1 standard air attenuation (~0.005 dB/m @ 1 kHz broadband, -3 dB cutoff at sqrt(3 / (k * d_m))).
    const float AirMediumGain = FMath::Exp(-5.75e-6f * AirDistCm);
    const float AirDistMeters = FMath::Max(1.0f, AirDistCm * 0.01f);
    const float AirCutoffHz = FMath::Clamp(43300.0f / FMath::Sqrt(AirDistMeters), 2200.0f, 20000.0f);

    // Bounded-pool liquid dispersion + Rayleigh/Fresnel impedance transmission across air<->water boundaries.
    const float LiquidMediumGain = FMath::Exp(-0.0018f * ClampedLiquidCm);
    const float BoundaryGain = AirLiquidInterfaceCount > 0
        ? FMath::Pow(0.16f, static_cast<float>(FMath::Min(AirLiquidInterfaceCount, 4)))
        : 1.0f;

    // Submerged tympanic/ossicular mass-loading and trapped ear-canal damping when listener head is underwater.
    const float SubmergedEarGain = SubmergedListenerDepthCm > 0.0f
        ? FMath::Lerp(0.55f, 0.42f, FMath::Clamp(SubmergedListenerDepthCm / 35.0f, 0.0f, 1.0f))
        : 1.0f;

    float SolidGain = 1.0f;
    float SolidCutoffHz = 20000.0f;
    if (SolidBarrierCount > 0 && SolidThicknessCm > 0.0f)
    {
        // Architectural Mass Law + structural flanking/internal viscoelastic damping scaled cleanly by thickness & density.
        const float SurfaceMassKgPerM2 = FMath::Max(1.0f, 10.0f * FMath::Max(0.2f, SolidAverageDensity) * SolidThicknessCm);
        const float ChiMassLaw = SurfaceMassKgPerM2 / 110.0f;
        const float MassLawFactor = FMath::Pow(1.0f + ChiMassLaw * ChiMassLaw, -0.28f);
        const float SolidInternalDamping = FMath::Exp(-0.0045f * SolidThicknessCm);
        const float ImpedanceJump = FMath::Pow(0.78f, static_cast<float>(FMath::Min(SolidBarrierCount, 4)));
        SolidGain = FMath::Clamp(ImpedanceJump * MassLawFactor * SolidInternalDamping, 0.04f, 0.90f);

        SolidCutoffHz = FMath::Clamp(
            5500.0f / (1.0f + 0.032f * FMath::Max(0.2f, SolidAverageDensity) * SolidThicknessCm),
            420.0f,
            9500.0f);
    }

    float LiquidCutoffHz = 20000.0f;
    if (ClampedLiquidCm > 0.5f || AirLiquidInterfaceCount > 0)
    {
        const float WaterViscousCutoff = FMath::Clamp(68000.0f / FMath::Max(ClampedLiquidCm, 45.0f), 320.0f, 1400.0f);
        const float InterfaceCapCutoff = AirLiquidInterfaceCount > 0 ? 520.0f : 1400.0f;
        LiquidCutoffHz = FMath::Min(WaterViscousCutoff, InterfaceCapCutoff);
    }
    if (SubmergedListenerDepthCm > 0.0f)
    {
        const float SubmergedEarCutoff = FMath::Lerp(320.0f, 190.0f, FMath::Clamp(SubmergedListenerDepthCm / 35.0f, 0.0f, 1.0f));
        LiquidCutoffHz = FMath::Min(LiquidCutoffHz, SubmergedEarCutoff);
    }

    OutTransmissionGain = FMath::Clamp(AirMediumGain * LiquidMediumGain * BoundaryGain * SubmergedEarGain * SolidGain, 0.0f, 1.0f);
    OutLowPassCutoffHz = FMath::Min(AirCutoffHz, FMath::Min(LiquidCutoffHz, SolidCutoffHz));
}

float UAcousticAudioSubsystem::ComputeSphericalSpreadingGain(
    float DistanceCm,
    float InnerRadiusCm,
    float ReferenceDistanceCm)
{
    const float SafeReference = FMath::Max(1.0f, ReferenceDistanceCm);
    const float SurfaceDistance = FMath::Max(0.0f, DistanceCm - FMath::Max(0.0f, InnerRadiusCm));
    if (SurfaceDistance <= SafeReference)
    {
        return 1.0f;
    }
    return FMath::Clamp(SafeReference / SurfaceDistance, 0.0f, 1.0f);
}

bool UAcousticAudioSubsystem::EvaluateWaterSubmersionAtPoint(
    const UWorld& World,
    const FVector& Point,
    float& OutWaterSurfaceZ,
    float& OutImmersionDepthCm)
{
    RefreshAcousticWaterCache(World);

    bool bSubmerged = false;
    float BestDepth = 0.0f;
    float BestSurfaceZ = 0.0f;

    FReadScopeLock ReadLock(GAcousticWaterCacheLock);
    if (const FAcousticWorldWaterSnapshot* Snap = GAcousticWaterCache.Find(World.GetUniqueID()))
    {
        for (const FAcousticWaterPhysicsVolEntry& Entry : Snap->PhysicsVolumes)
        {
            const APhysicsVolume* Volume = Entry.Volume.Get();
            if (Volume && Volume->bWaterVolume && Volume->EncompassesPoint(Point))
            {
                const float SurfaceZ = static_cast<float>(Entry.Bounds.Max.Z);
                const float DepthCm = FMath::Max(0.1f, SurfaceZ - static_cast<float>(Point.Z));
                if (!bSubmerged || DepthCm > BestDepth)
                {
                    bSubmerged = true;
                    BestDepth = DepthCm;
                    BestSurfaceZ = SurfaceZ;
                }
            }
        }

        for (const FAcousticWaterBodyEntry& Entry : Snap->WaterBodies)
        {
            float CandidateSurfaceZ = 0.0f;
            float CandidateDepth = 0.0f;
            if (EvaluateWaterBodySubmersionCached(Entry, Point, CandidateSurfaceZ, CandidateDepth))
            {
                if (!bSubmerged || CandidateDepth > BestDepth)
                {
                    bSubmerged = true;
                    BestDepth = CandidateDepth;
                    BestSurfaceZ = CandidateSurfaceZ;
                }
            }
        }
    }

    OutWaterSurfaceZ = BestSurfaceZ;
    OutImmersionDepthCm = BestDepth;
    return bSubmerged;
}

FVector UAcousticAudioSubsystem::ResolvePawnHeadLocation(const AActor& ListenerPawn)
{
    if (const USkeletalMeshComponent* Mesh = ListenerPawn.FindComponentByClass<USkeletalMeshComponent>())
    {
        for (const FName SocketName : { FName(TEXT("head")), FName(TEXT("Head")), FName(TEXT("neck_01")) })
        {
            if (Mesh->DoesSocketExist(SocketName))
            {
                return Mesh->GetSocketLocation(SocketName);
            }
        }
    }
    if (const UCapsuleComponent* Capsule = ListenerPawn.FindComponentByClass<UCapsuleComponent>())
    {
        return Capsule->GetComponentLocation() + FVector(0.0, 0.0, Capsule->GetScaledCapsuleHalfHeight() * 0.72);
    }
    return ListenerPawn.GetActorLocation() + FVector(0.0, 0.0, 65.0);
}

FAcousticSourcePathResult UAcousticAudioSubsystem::EvaluateSourceAcousticPath(
    const UWorld& World,
    const FVector& SourceLocation,
    const FVector& ListenerLocation,
    const FAcousticEnvironmentState& Environment,
    const TArray<const AActor*>& IgnoredActors,
    float SourceBaseVolume,
    bool bListenerSubmerged)
{
    FAcousticSourcePathResult Result;
    Result.bEvaluated = true;

    const FVector Delta = ListenerLocation - SourceLocation;
    Result.DistanceCm = static_cast<float>(Delta.Size());

    float SourceSurfaceZ = 0.0f;
    float SourceDepthCm = 0.0f;
    const bool bSourceSubmerged = EvaluateWaterSubmersionAtPoint(World, SourceLocation, SourceSurfaceZ, SourceDepthCm);

    if (Result.DistanceCm < 25.0f && !bListenerSubmerged && !bSourceSubmerged)
    {
        Result.DirectVisibility = 1.0f;
        Result.DiffractionVisibility = 1.0f;
        Result.TransmissionGain = 1.0f;
        Result.LowPassCutoffHz = 20000.0f;
        Result.EffectivePropagatedAmplitude = FMath::Max(0.0f, SourceBaseVolume);
        Result.ReverbSendLevel = FMath::Clamp(0.12f + Environment.EnclosureRatio * 0.25f, 0.08f, 0.65f);
        return Result;
    }

    // Keep submerged emission points strictly below the water surface so shallow footsteps/beacons trace through water first.
    const float SafeLiftCm = bSourceSubmerged
        ? FMath::Min(4.0f, FMath::Max(0.0f, SourceDepthCm - 2.0f))
        : 4.0f;
    const FVector SourceTraceOrigin = SourceLocation + FVector(0.0, 0.0, SafeLiftCm);
    const FCollisionQueryParams Params = BuildAcousticTraceParams(IgnoredActors);

    float ListenerSurfaceZ = 0.0f;
    float ListenerDepthCm = 0.0f;
    const bool bEndpointInWater = bListenerSubmerged ||
        EvaluateWaterSubmersionAtPoint(World, ListenerLocation, ListenerSurfaceZ, ListenerDepthCm);
    const float EffectiveListenerDepthCm = bEndpointInWater ? FMath::Max(ListenerDepthCm, 22.0f) : 0.0f;

    float SegmentGain = 1.0f;
    float SegmentCutoffHz = 20000.0f;
    int32 SolidBarriers = 0;
    float LiquidPathCm = 0.0f;
    int32 AirLiquidInterfaces = 0;
    TraceWorldSegmentTransmission(
        World, SourceTraceOrigin, ListenerLocation, Params,
        SegmentGain, SegmentCutoffHz, SolidBarriers, LiquidPathCm, AirLiquidInterfaces, bEndpointInWater);

    Result.LiquidPathCm = LiquidPathCm;
    Result.AirLiquidInterfaceCount = AirLiquidInterfaces;

    const bool bDirectBlocked = SolidBarriers > 0;
    const bool bMediumAltered = LiquidPathCm > 0.5f || AirLiquidInterfaces > 0 || bEndpointInWater || bSourceSubmerged;
    Result.DirectVisibility = bDirectBlocked ? 0.0f : 1.0f;

    const float SpreadingGain = ComputeSphericalSpreadingGain(Result.DistanceCm);
    const float SafeSourceVol = FMath::Max(0.0f, SourceBaseVolume);
    const float MinThreshold = GetMinAudibleAmplitudeThreshold();

    if (!bDirectBlocked)
    {
        Result.bHasOpenAirPath = true;
        Result.BestAirDetourRatio = 1.0f;
        Result.DiffractionVisibility = 1.0f;
        Result.TransmissionGain = SegmentGain;
        Result.LowPassCutoffHz = SegmentCutoffHz;
    }
    else
    {
        const float PreDiffractionAmplitude = SafeSourceVol * SpreadingGain * FMath::Max(SegmentGain, 0.70f);
        if (PreDiffractionAmplitude <= MinThreshold * 0.5f)
        {
            Result.bHasOpenAirPath = false;
            Result.BestAirDetourRatio = 4.0f;
            Result.DiffractionVisibility = 0.0f;
            Result.TransmissionGain = SegmentGain;
            Result.LowPassCutoffHz = SegmentCutoffHz;
        }
        else
        {
            bool bOpenAirPath = false;
            float OpenPathFraction = 0.0f;
            float BestDetourRatio = 4.0f;
            float BestDetourLiquidCm = 0.0f;
            int32 BestDetourInterfaces = 0;
            EvaluateAirDetourPaths(
                World, SourceTraceOrigin, ListenerLocation, Params, Result.DistanceCm,
                bOpenAirPath, OpenPathFraction, BestDetourRatio, BestDetourLiquidCm, BestDetourInterfaces);

            Result.bHasOpenAirPath = bOpenAirPath;
            Result.BestAirDetourRatio = BestDetourRatio;

            if (bOpenAirPath)
            {
                // Partial obstacle: physical Maekawa/Kurze-Anderson barrier diffraction over/around open air paths.
                Result.DiffractionVisibility = FMath::Clamp(FMath::Max(OpenPathFraction, 0.35f), 0.0f, 1.0f);
                const float AirSpeedCmPerSec = GetConfiguredAirSoundSpeedCmPerSec();
                const float DeltaCm = FMath::Max(5.0f, (BestDetourRatio - 1.0f) * Result.DistanceCm);
                const float CharWavelengthCm = AirSpeedCmPerSec / 400.0f;
                const float FresnelN = (2.0f * DeltaCm) / CharWavelengthCm;
                const float DetourSpread = 1.0f / FMath::Clamp(BestDetourRatio, 1.0f, 3.5f);
                const float FresnelFactor = 1.0f / FMath::Sqrt(1.0f + 0.38f * FresnelN);
                const float OpennessWeight = FMath::Lerp(0.76f, 1.0f, OpenPathFraction);
                const float MaekawaGain = FMath::Clamp(DetourSpread * FresnelFactor * OpennessWeight, 0.42f, 0.90f);

                const float DetourTotalDistCm = FMath::Max(25.0f, Result.DistanceCm * BestDetourRatio);
                float DetourMediumGain = 1.0f;
                float DetourMediumCutoff = 20000.0f;
                EvaluateSegmentTransmissionPhysics(
                    DetourTotalDistCm,
                    0.0f,
                    2.4f,
                    0,
                    BestDetourLiquidCm,
                    BestDetourInterfaces,
                    DetourMediumGain,
                    DetourMediumCutoff,
                    EffectiveListenerDepthCm);

                const float DiffractedPathGain = MaekawaGain * DetourMediumGain;
                const float MaekawaCutoffHz = FMath::Clamp(
                    (12.0f * AirSpeedCmPerSec) / FMath::Max(DeltaCm, 30.0f),
                    1800.0f,
                    14500.0f);

                if (DiffractedPathGain >= SegmentGain)
                {
                    Result.TransmissionGain = FMath::Clamp(DiffractedPathGain, 0.0f, 0.92f);
                    Result.LowPassCutoffHz = FMath::Min(MaekawaCutoffHz, DetourMediumCutoff);
                    Result.LiquidPathCm = BestDetourLiquidCm;
                    Result.AirLiquidInterfaceCount = BestDetourInterfaces;
                }
                else
                {
                    Result.TransmissionGain = SegmentGain;
                    Result.LowPassCutoffHz = SegmentCutoffHz;
                }
            }
            else
            {
                // Complete obstacle with no air path anywhere -> solid Mass-Law transmission scaled by wall thickness.
                Result.DiffractionVisibility = 0.0f;
                Result.TransmissionGain = SegmentGain;
                Result.LowPassCutoffHz = SegmentCutoffHz;
            }
        }
    }

    if (bEndpointInWater)
    {
        const float MaxUnderwaterCutoff = FMath::Lerp(320.0f, 190.0f, FMath::Clamp(EffectiveListenerDepthCm / 35.0f, 0.0f, 1.0f));
        Result.LowPassCutoffHz = FMath::Min(Result.LowPassCutoffHz, MaxUnderwaterCutoff);
    }

    const bool bUsesUnderwaterPropagation =
        bEndpointInWater || bSourceSubmerged || Result.LiquidPathCm > 0.5f || Result.AirLiquidInterfaceCount > 0;
    Result.UnderwaterGainMultiplier = bUsesUnderwaterPropagation ? GetUnderwaterVolumeMultiplier() : 1.0f;

    Result.EffectivePropagatedAmplitude =
        SafeSourceVol * SpreadingGain * Result.TransmissionGain * Result.UnderwaterGainMultiplier;
    if (Result.EffectivePropagatedAmplitude <= MinThreshold)
    {
        Result.bBelowAudibleThreshold = true;
        Result.TransmissionGain = 0.0f;
    }
    else if (Result.EffectivePropagatedAmplitude < MinThreshold * 1.6f)
    {
        const float Taper = FMath::SmoothStep(MinThreshold, MinThreshold * 1.6f, Result.EffectivePropagatedAmplitude);
        Result.TransmissionGain *= Taper;
    }

    const float DistanceReverb = FMath::GetMappedRangeValueClamped(
        FVector2D(150.0f, 4500.0f),
        FVector2D(0.14f, 0.72f),
        Result.DistanceCm);
    const float OcclusionReverbBoost = (bDirectBlocked || bMediumAltered) ? 0.28f : 0.0f;
    const float EnclosureBoost = Environment.EnclosureRatio * 0.38f + Environment.CeilingEnclosureRatio * 0.22f;
    Result.ReverbSendLevel = FMath::Clamp(DistanceReverb + OcclusionReverbBoost + EnclosureBoost, 0.10f, 1.0f);

    return Result;
}

void UAcousticAudioSubsystem::EnsureAcousticAssetsLoaded()
{
    if (bAssetsInitialized)
    {
        return;
    }
    bAssetsInitialized = true;

    const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
    if (Settings)
    {
        if (!Settings->ReverbSubmixAsset.IsNull())
        {
            ReverbSubmixAsset = Settings->ReverbSubmixAsset.LoadSynchronous();
        }
        if (!Settings->ReverbPresetAsset.IsNull())
        {
            ReverbPresetAsset = Settings->ReverbPresetAsset.LoadSynchronous();
        }
        if (!Settings->DefaultAttenuationAsset.IsNull())
        {
            DefaultAttenuationAsset = Settings->DefaultAttenuationAsset.LoadSynchronous();
        }
    }

    if (ReverbPresetAsset && !bHasSavedReverbSettings)
    {
        SavedReverbSettingsSnapshot.SetNumUninitialized(sizeof(FSubmixEffectReverbSettings));
        FMemory::Memcpy(SavedReverbSettingsSnapshot.GetData(), &ReverbPresetAsset->Settings, sizeof(FSubmixEffectReverbSettings));
        bHasSavedReverbSettings = true;
    }

    if (DefaultAttenuationAsset)
    {
        ConfigureAcousticAttenuationSettings(DefaultAttenuationAsset->Attenuation, ReverbSubmixAsset);
    }

    if (!FallbackAttenuation)
    {
        FallbackAttenuation = NewObject<USoundAttenuation>(this, TEXT("AcousticFallbackAttenuation"));
        ConfigureAcousticAttenuationSettings(FallbackAttenuation->Attenuation, ReverbSubmixAsset);
    }

    if (!DynamicReverbEffect)
    {
        DynamicReverbEffect = NewObject<UReverbEffect>(this, TEXT("AcousticDynamicReverb"));
        DynamicReverbEffect->bBypassEarlyReflections = false;
        DynamicReverbEffect->bBypassLateReflections = false;
        DynamicReverbEffect->AirAbsorptionGainHF = 0.992f;
        DynamicReverbEffect->DecayHFRatio = 0.78f;
        DynamicReverbEffect->Gain = 0.42f;
    }
}

USoundAttenuation* UAcousticAudioSubsystem::GetAcousticAttenuation() const
{
    return DefaultAttenuationAsset ? DefaultAttenuationAsset.Get() : FallbackAttenuation.Get();
}

float UAcousticAudioSubsystem::GetGlobalVolumeMultiplier()
{
    const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
    return Settings ? FMath::Clamp(Settings->GlobalVolumeMultiplier, 0.05f, 16.0f) : 1.0f;
}

float UAcousticAudioSubsystem::GetUnderwaterVolumeMultiplier()
{
    const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
    return Settings ? FMath::Clamp(Settings->UnderwaterVolumeMultiplier, 0.25f, 16.0f) : 4.0f;
}

float UAcousticAudioSubsystem::GetEmitterVolumeMultiplier()
{
    const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
    return Settings ? FMath::Clamp(Settings->EmitterVolumeMultiplier, 0.05f, 16.0f) : 4.0f;
}

float UAcousticAudioSubsystem::GetMinAudibleAmplitudeThreshold()
{
    const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
    return Settings ? FMath::Clamp(Settings->MinAudibleAmplitudeThreshold, 0.00005f, 0.1f) : DefaultMinAudibleAmplitudeThreshold;
}

void UAcousticAudioSubsystem::RegisterSpatialAudioComponent(UAudioComponent* AudioComponent, float BaseVolumeOverride)
{
    UWorld* World = GetWorld();
    if (!World || !IsValid(AudioComponent) || World->GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer())
    {
        return;
    }
    if (!ShouldManageAudioComponent(*AudioComponent, *World, false))
    {
        return;
    }

    EnsureAcousticAssetsLoaded();

    for (FTrackedAudioEntry& Existing : TrackedAudio)
    {
        if (Existing.Component.Get() == AudioComponent)
        {
            if (BaseVolumeOverride >= 0.0f)
            {
                Existing.BaseVolume = BaseVolumeOverride;
            }
            if (!AudioComponent->AttenuationSettings && !AudioComponent->bOverrideAttenuation)
            {
                AudioComponent->SetAttenuationSettings(GetAcousticAttenuation());
            }
            FVector CameraLoc = FVector::ZeroVector;
            FVector ListenerFwd = FVector::ForwardVector;
            FVector EffectiveEarLoc = FVector::ZeroVector;
            AActor* ListenerPawn = nullptr;
            bool bHeadSubmerged = false;
            if (ResolveListenerReception(CameraLoc, ListenerFwd, EffectiveEarLoc, ListenerPawn, bHeadSubmerged))
            {
                UpdateTrackedAudioComponent(Existing, CameraLoc, EffectiveEarLoc, ListenerPawn, bHeadSubmerged, World->GetTimeSeconds(), 1.0f, true);
            }
            return;
        }
    }

    const FObjectKey CompKey(AudioComponent);
    float ResolvedBaseVolume = AudioComponent->VolumeMultiplier;
    if (BaseVolumeOverride >= 0.0f)
    {
        ResolvedBaseVolume = BaseVolumeOverride;
    }
    else if (const FTrackedComponentVolume* Previous = KnownComponentVolumes.Find(CompKey))
    {
        if (FMath::IsNearlyEqual(AudioComponent->VolumeMultiplier, Previous->LastAppliedVolume, 1e-3f))
        {
            ResolvedBaseVolume = Previous->BaseVolume;
        }
    }

    FTrackedAudioEntry Entry;
    Entry.Component = AudioComponent;
    Entry.BaseVolume = ResolvedBaseVolume;

    if (!AudioComponent->AttenuationSettings && !AudioComponent->bOverrideAttenuation)
    {
        AudioComponent->SetAttenuationSettings(GetAcousticAttenuation());
    }

    FVector CameraLoc = FVector::ZeroVector;
    FVector ListenerFwd = FVector::ForwardVector;
    FVector EffectiveEarLoc = FVector::ZeroVector;
    AActor* ListenerPawn = nullptr;
    bool bHeadSubmerged = false;
    if (ResolveListenerReception(CameraLoc, ListenerFwd, EffectiveEarLoc, ListenerPawn, bHeadSubmerged))
    {
        UpdateTrackedAudioComponent(Entry, CameraLoc, EffectiveEarLoc, ListenerPawn, bHeadSubmerged, World->GetTimeSeconds(), 1.0f, true);
    }
    else
    {
        const float InitialVolume = Entry.BaseVolume * GetGlobalVolumeMultiplier();
        AudioComponent->SetVolumeMultiplier(InitialVolume);
        KnownComponentVolumes.Add(CompKey, FTrackedComponentVolume{ Entry.BaseVolume, InitialVolume });
    }

    TrackedAudio.Add(Entry);
}

void UAcousticAudioSubsystem::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    UWorld* World = GetWorld();
    if (!World || World->GetNetMode() == NM_DedicatedServer || IsRunningDedicatedServer() || DeltaTime <= SMALL_NUMBER)
    {
        return;
    }

    EnsureAcousticAssetsLoaded();

    FVector CameraLoc = FVector::ZeroVector;
    FVector ListenerFwd = FVector::ForwardVector;
    FVector EffectiveEarLoc = FVector::ZeroVector;
    AActor* ListenerPawn = nullptr;
    bool bHeadSubmerged = false;
    if (!ResolveListenerReception(CameraLoc, ListenerFwd, EffectiveEarLoc, ListenerPawn, bHeadSubmerged))
    {
        return;
    }

    SampleListenerEnvironment(DeltaTime, CameraLoc, EffectiveEarLoc, ListenerPawn, bHeadSubmerged);
    ApplyEnvironmentToAudioSystem(DeltaTime);

    const double WorldTime = World->GetTimeSeconds();
    if (WorldTime - LastDiscoveryTime >= SourceDiscoverIntervalSec)
    {
        LastDiscoveryTime = WorldTime;
        DiscoverWorldAudioComponents();
    }

    for (int32 Index = TrackedAudio.Num() - 1; Index >= 0; --Index)
    {
        UAudioComponent* Comp = TrackedAudio[Index].Component.Get();
        if (!IsValid(Comp) || !Comp->IsPlaying())
        {
            TrackedAudio.RemoveAtSwap(Index);
            continue;
        }
        UpdateTrackedAudioComponent(TrackedAudio[Index], CameraLoc, EffectiveEarLoc, ListenerPawn, bHeadSubmerged, WorldTime, DeltaTime, false);
    }
}

bool UAcousticAudioSubsystem::ResolveListenerPose(
    FVector& OutLocation, FVector& OutForward, AActor*& OutListenerPawn) const
{
    FVector EffectiveEar = FVector::ZeroVector;
    bool bHeadSubmerged = false;
    return ResolveListenerReception(OutLocation, OutForward, EffectiveEar, OutListenerPawn, bHeadSubmerged);
}

bool UAcousticAudioSubsystem::ResolveListenerReception(
    FVector& OutCameraLocation,
    FVector& OutForward,
    FVector& OutEffectiveEarLocation,
    AActor*& OutListenerPawn,
    bool& OutHeadSubmerged) const
{
    const UWorld* World = GetWorld();
    if (!World)
    {
        return false;
    }

    for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
    {
        APlayerController* PC = It->Get();
        if (!PC || !PC->IsLocalController())
        {
            continue;
        }

        FRotator ViewRotation = FRotator::ZeroRotator;
        PC->GetPlayerViewPoint(OutCameraLocation, ViewRotation);
        OutForward = ViewRotation.Vector();
        OutListenerPawn = PC->GetPawn();
        OutHeadSubmerged = false;

        if (OutListenerPawn)
        {
            const FVector HeadLoc = ResolvePawnHeadLocation(*OutListenerPawn);
            OutEffectiveEarLocation = HeadLoc;
            PC->SetAudioListenerOverride(nullptr, HeadLoc, ViewRotation);
            PC->SetAudioListenerAttenuationOverride(nullptr, HeadLoc);
            ActiveListenerPC = PC;

            float HeadWaterZ = 0.0f;
            float HeadImmersion = 0.0f;
            if (EvaluateWaterSubmersionAtPoint(*World, HeadLoc, HeadWaterZ, HeadImmersion))
            {
                OutHeadSubmerged = true;
            }
        }
        else
        {
            OutEffectiveEarLocation = OutCameraLocation;
            float CamWaterZ = 0.0f;
            float CamImmersion = 0.0f;
            if (EvaluateWaterSubmersionAtPoint(*World, OutCameraLocation, CamWaterZ, CamImmersion))
            {
                OutHeadSubmerged = true;
            }
        }
        return true;
    }

    return false;
}

void UAcousticAudioSubsystem::SampleListenerEnvironment(
    float DeltaTime,
    const FVector& ListenerLocation,
    const FVector& EffectiveEarLocation,
    const AActor* ListenerPawn,
    bool bHeadSubmerged)
{
    const UWorld* World = GetWorld();
    if (!World || ProbeDirections.IsEmpty())
    {
        return;
    }

    const float MaxRayCm = GetConfiguredMaxEnvironmentRayCm();
    const float AirSpeedCmPerSec = GetConfiguredAirSoundSpeedCmPerSec();
    const float LiquidSpeedCmPerSec = GetConfiguredLiquidSoundSpeedCmPerSec();

    TArray<const AActor*> Ignored;
    if (ListenerPawn)
    {
        Ignored.Add(ListenerPawn);
    }
    const FCollisionQueryParams Params = BuildAcousticTraceParams(Ignored);

    const FVector ProbeBase = EffectiveEarLocation;
    for (int32 Step = 0; Step < RaysPerTick; ++Step)
    {
        const int32 Index = ProbeCursor % ProbeDirections.Num();
        ++ProbeCursor;

        const FVector& Dir = ProbeDirections[Index];
        const FVector TraceEnd = ProbeBase + Dir * MaxRayCm;
        FRaySample Sample;
        Sample.bOverhead = Dir.Z > 0.45f;

        FHitResult Hit1;
        bool bIsLiquid = false;
        float Restitution = 0.25f;
        float Density = 2.4f;
        if (TraceAcousticSurfaceProbe(*World, ProbeBase, TraceEnd, Params, Hit1, bIsLiquid, Restitution, Density))
        {
            Sample.bHit = true;
            Sample.bLiquid = bIsLiquid;
            Sample.EffectivePathCm = Hit1.Distance;
        }
        else
        {
            Sample.bHit = false;
            Sample.bLiquid = false;
            Sample.EffectivePathCm = MaxRayCm;
        }

        ProbeSamples[Index] = Sample;
    }

    int32 HitCount = 0;
    int32 LiquidHits = 0;
    int32 OverheadCount = 0;
    int32 OverheadHits = 0;
    float SumPathCm = 0.0f;
    TArray<float> HitPaths;
    HitPaths.Reserve(ProbeSamples.Num());

    for (const FRaySample& Sample : ProbeSamples)
    {
        if (Sample.bHit)
        {
            ++HitCount;
            if (Sample.bLiquid)
            {
                ++LiquidHits;
            }
            SumPathCm += Sample.EffectivePathCm;
            HitPaths.Add(Sample.EffectivePathCm);
        }
        else
        {
            SumPathCm += MaxRayCm * 0.65f;
        }

        if (Sample.bOverhead)
        {
            ++OverheadCount;
            if (Sample.bHit)
            {
                ++OverheadHits;
            }
        }
    }

    const float EnclosureRatio = static_cast<float>(HitCount) / static_cast<float>(ProbeSamples.Num());
    const float LiquidFraction = HitCount > 0 ? static_cast<float>(LiquidHits) / static_cast<float>(HitCount) : 0.0f;
    const float CeilingRatio = OverheadCount > 0
        ? static_cast<float>(OverheadHits) / static_cast<float>(OverheadCount)
        : 0.0f;
    const float MeanPath = SumPathCm / static_cast<float>(ProbeSamples.Num());

    TargetEnvironment = EvaluateEnvironmentFromRayMetrics(EnclosureRatio, CeilingRatio, MeanPath);

    float WaterSurfaceZ = 0.0f;
    float WaterImmersionCm = 0.0f;
    const bool bSubmerged = bHeadSubmerged ||
        EvaluateWaterSubmersionAtPoint(*World, EffectiveEarLocation, WaterSurfaceZ, WaterImmersionCm);
    TargetEnvironment.bListenerSubmerged = bSubmerged;
    if (bSubmerged)
    {
        TargetEnvironment.GainHF = 0.08f;
        TargetEnvironment.DecayTimeSeconds = FMath::Clamp(TargetEnvironment.DecayTimeSeconds, 1.35f, 2.25f);
        TargetEnvironment.WetLevel = FMath::Clamp(TargetEnvironment.WetLevel + 0.18f, 0.28f, 0.50f);
    }
    else if (LiquidFraction > 0.05f)
    {
        TargetEnvironment.GainHF = FMath::Clamp(TargetEnvironment.GainHF + LiquidFraction * 0.22f, 0.24f, 0.92f);
        TargetEnvironment.Diffusion = FMath::Clamp(TargetEnvironment.Diffusion - LiquidFraction * 0.18f, 0.25f, 0.90f);
    }

    if (HitPaths.Num() >= 4)
    {
        HitPaths.Sort();
        const float P25Cm = HitPaths[HitPaths.Num() / 4];
        const float P75Cm = HitPaths[(HitPaths.Num() * 3) / 4];
        const float SpreadCm = FMath::Max(0.0f, P75Cm - P25Cm);
        const float SoundSpeedCmPerSec = bSubmerged ? LiquidSpeedCmPerSec : AirSpeedCmPerSec;
        const float SpreadDelaySec = (2.0f * SpreadCm) / SoundSpeedCmPerSec;
        const float EarlyRoundTripSec = (2.0f * P25Cm) / SoundSpeedCmPerSec;

        TargetEnvironment.ReflectionsDelay = FMath::Clamp(
            FMath::Lerp(TargetEnvironment.ReflectionsDelay, EarlyRoundTripSec, 0.45f),
            0.005f, 0.24f);
        TargetEnvironment.LateDelay = FMath::Clamp(
            TargetEnvironment.LateDelay + SpreadDelaySec * 0.65f,
            0.012f, 0.10f);
    }

    const float InterpSpeed = 3.0f;
    CurrentEnvironment.EnclosureRatio = FMath::FInterpTo(CurrentEnvironment.EnclosureRatio, TargetEnvironment.EnclosureRatio, DeltaTime, InterpSpeed);
    CurrentEnvironment.CeilingEnclosureRatio = FMath::FInterpTo(CurrentEnvironment.CeilingEnclosureRatio, TargetEnvironment.CeilingEnclosureRatio, DeltaTime, InterpSpeed);
    CurrentEnvironment.MeanFreePathCm = FMath::FInterpTo(CurrentEnvironment.MeanFreePathCm, TargetEnvironment.MeanFreePathCm, DeltaTime, InterpSpeed);
    CurrentEnvironment.DecayTimeSeconds = FMath::FInterpTo(CurrentEnvironment.DecayTimeSeconds, TargetEnvironment.DecayTimeSeconds, DeltaTime, InterpSpeed);
    CurrentEnvironment.ReflectionsGain = FMath::FInterpTo(CurrentEnvironment.ReflectionsGain, TargetEnvironment.ReflectionsGain, DeltaTime, InterpSpeed);
    CurrentEnvironment.ReflectionsDelay = FMath::FInterpTo(CurrentEnvironment.ReflectionsDelay, TargetEnvironment.ReflectionsDelay, DeltaTime, InterpSpeed);
    CurrentEnvironment.LateGain = FMath::FInterpTo(CurrentEnvironment.LateGain, TargetEnvironment.LateGain, DeltaTime, InterpSpeed);
    CurrentEnvironment.LateDelay = FMath::FInterpTo(CurrentEnvironment.LateDelay, TargetEnvironment.LateDelay, DeltaTime, InterpSpeed);
    CurrentEnvironment.WetLevel = FMath::FInterpTo(CurrentEnvironment.WetLevel, TargetEnvironment.WetLevel, DeltaTime, InterpSpeed);
    CurrentEnvironment.Diffusion = FMath::FInterpTo(CurrentEnvironment.Diffusion, TargetEnvironment.Diffusion, DeltaTime, InterpSpeed);
    CurrentEnvironment.Density = FMath::FInterpTo(CurrentEnvironment.Density, TargetEnvironment.Density, DeltaTime, InterpSpeed);
    CurrentEnvironment.GainHF = FMath::FInterpTo(CurrentEnvironment.GainHF, TargetEnvironment.GainHF, DeltaTime, InterpSpeed);
    CurrentEnvironment.bListenerSubmerged = bSubmerged;
}

void UAcousticAudioSubsystem::ApplyEnvironmentToAudioSystem(float DeltaTime)
{
    if (ReverbPresetAsset)
    {
        FSubmixEffectReverbSettings SubmixSettings = ReverbPresetAsset->Settings;
        SubmixSettings.bBypass = false;
        SubmixSettings.bBypassEarlyReflections = false;
        SubmixSettings.bBypassLateReflections = false;
        SubmixSettings.DecayTime = CurrentEnvironment.DecayTimeSeconds;
        SubmixSettings.ReflectionsGain = CurrentEnvironment.ReflectionsGain;
        SubmixSettings.ReflectionsDelay = CurrentEnvironment.ReflectionsDelay;
        SubmixSettings.LateGain = CurrentEnvironment.LateGain;
        SubmixSettings.LateDelay = CurrentEnvironment.LateDelay;
        SubmixSettings.WetLevel = CurrentEnvironment.WetLevel;
        SubmixSettings.DryLevel = 0.0f;
        SubmixSettings.Diffusion = CurrentEnvironment.Diffusion;
        SubmixSettings.Density = CurrentEnvironment.Density;
        SubmixSettings.GainHF = CurrentEnvironment.GainHF;
        SubmixSettings.Gain = 0.45f;
        ReverbPresetAsset->Settings = SubmixSettings;
        ReverbPresetAsset->SetSettings(SubmixSettings);
    }

    if (DynamicReverbEffect)
    {
        DynamicReverbEffect->DecayTime = CurrentEnvironment.DecayTimeSeconds;
        DynamicReverbEffect->ReflectionsGain = CurrentEnvironment.ReflectionsGain;
        DynamicReverbEffect->ReflectionsDelay = CurrentEnvironment.ReflectionsDelay;
        DynamicReverbEffect->LateGain = CurrentEnvironment.LateGain;
        DynamicReverbEffect->LateDelay = CurrentEnvironment.LateDelay;
        DynamicReverbEffect->Diffusion = CurrentEnvironment.Diffusion;
        DynamicReverbEffect->Density = CurrentEnvironment.Density;
        DynamicReverbEffect->GainHF = CurrentEnvironment.GainHF;

        if (const UWorld* World = GetWorld())
        {
            if (FAudioDeviceHandle AudioDevice = World->GetAudioDevice())
            {
                AudioDevice->ActivateReverbEffect(
                    DynamicReverbEffect,
                    AcousticReverbTag,
                    10.0f,
                    FMath::Clamp(CurrentEnvironment.WetLevel * 1.4f, 0.1f, 0.85f),
                    0.25f);
                bReverbActivated = true;
            }
        }
    }
}

void UAcousticAudioSubsystem::DiscoverWorldAudioComponents()
{
    const UWorld* World = GetWorld();
    if (!World)
    {
        return;
    }

    for (auto It = KnownComponentVolumes.CreateIterator(); It; ++It)
    {
        if (!It.Key().ResolveObjectPtr())
        {
            It.RemoveCurrent();
        }
    }

    for (TObjectIterator<UAudioComponent> It; It; ++It)
    {
        UAudioComponent* Comp = *It;
        if (!IsValid(Comp) || !ShouldManageAudioComponent(*Comp, *World, true))
        {
            continue;
        }
        RegisterSpatialAudioComponent(Comp);
    }
}

bool UAcousticAudioSubsystem::ShouldManageAudioComponent(
    const UAudioComponent& AudioComponent, const UWorld& World, bool bRequirePlaying)
{
    if (AudioComponent.GetWorld() != &World || AudioComponent.bIsUISound || !AudioComponent.bAllowSpatialization)
    {
        return false;
    }
    if (AudioComponent.ComponentTags.Contains(AcousticReflectionVoiceTag))
    {
        return false;
    }
    if (bRequirePlaying && !AudioComponent.IsPlaying())
    {
        return false;
    }

    const USoundBase* Sound = AudioComponent.Sound;
    if (!Sound)
    {
        return false;
    }

    const UAcousticAudioSettings* Settings = GetDefault<UAcousticAudioSettings>();
    if (Settings && !Settings->AmbientExclusionPathFragments.IsEmpty())
    {
        const FString SoundPath = Sound->GetPathName();
        for (const FString& Fragment : Settings->AmbientExclusionPathFragments)
        {
            if (!Fragment.IsEmpty() && SoundPath.Contains(Fragment))
            {
                return false;
            }
        }
    }
    return true;
}

void UAcousticAudioSubsystem::UpdateTrackedAudioComponent(
    FTrackedAudioEntry& Entry,
    const FVector& CameraLocation,
    const FVector& EffectiveEarLocation,
    const AActor* ListenerPawn,
    bool bHeadSubmerged,
    double WorldTime,
    float DeltaTime,
    bool bForceImmediate)
{
    UAudioComponent* Comp = Entry.Component.Get();
    UWorld* World = GetWorld();
    if (!IsValid(Comp) || !World)
    {
        return;
    }

    if (!bForceImmediate && (WorldTime - Entry.LastTraceTime) < SourceRetraceIntervalSec)
    {
        return;
    }
    Entry.LastTraceTime = WorldTime;

    const FVector EvalListenerLocation = EffectiveEarLocation;
    const float MaxTraceCm = GetConfiguredMaxAudibleSourceTraceCm();
    const FVector SourceLocation = Comp->GetComponentLocation();
    const float DirectDistanceCm = static_cast<float>(FVector::Dist(SourceLocation, EvalListenerLocation));
    const float CoarseAmplitude = Entry.BaseVolume * ComputeSphericalSpreadingGain(DirectDistanceCm);
    const float MinThreshold = GetMinAudibleAmplitudeThreshold();
    if (CoarseAmplitude <= MinThreshold || (DirectDistanceCm > MaxTraceCm && CoarseAmplitude <= MinThreshold * 1.5f))
    {
        Entry.CurrentGain = 0.0f;
        Entry.CurrentCutoffHz = 900.0f;
        Comp->SetVolumeMultiplier(0.0f);
        KnownComponentVolumes.Add(FObjectKey(Comp), FTrackedComponentVolume{ Entry.BaseVolume, 0.0f });
        Comp->bEnableLowPassFilter = true;
        Comp->LowPassFilterFrequency = 900.0f;
        Comp->SetLowPassFilterEnabled(true);
        Comp->SetLowPassFilterFrequency(900.0f);
        return;
    }

    TArray<const AActor*> Ignored;
    if (ListenerPawn)
    {
        Ignored.Add(ListenerPawn);
    }
    if (const AActor* Owner = Comp->GetOwner())
    {
        Ignored.Add(Owner);
    }

    const FAcousticSourcePathResult Path = EvaluateSourceAcousticPath(
        *World, SourceLocation, EvalListenerLocation, CurrentEnvironment, Ignored, Entry.BaseVolume, bHeadSubmerged);

    const float TargetEffectiveGain = Path.bBelowAudibleThreshold
        ? 0.0f
        : Path.TransmissionGain * Path.UnderwaterGainMultiplier;
    const float InterpAlpha = bForceImmediate ? 1.0f : FMath::Clamp(DeltaTime * 12.0f, 0.25f, 1.0f);
    Entry.CurrentGain = FMath::Lerp(Entry.CurrentGain, TargetEffectiveGain, InterpAlpha);
    Entry.CurrentCutoffHz = FMath::Lerp(Entry.CurrentCutoffHz, Path.LowPassCutoffHz, InterpAlpha);
    Entry.CurrentReverbSend = FMath::Lerp(Entry.CurrentReverbSend, Path.ReverbSendLevel, InterpAlpha);

    const float OutputVolume = Entry.BaseVolume * Entry.CurrentGain * GetGlobalVolumeMultiplier();
    Comp->SetVolumeMultiplier(OutputVolume);
    KnownComponentVolumes.Add(FObjectKey(Comp), FTrackedComponentVolume{ Entry.BaseVolume, OutputVolume });
    Comp->bEnableLowPassFilter = true;
    Comp->LowPassFilterFrequency = Entry.CurrentCutoffHz;
    Comp->SetLowPassFilterEnabled(true);
    Comp->SetLowPassFilterFrequency(Entry.CurrentCutoffHz);

    if (ReverbSubmixAsset)
    {
        Comp->SetSubmixSend(ReverbSubmixAsset, Entry.CurrentReverbSend);
    }

    // Schedule speed-of-sound staggered directional early reflections only when the propagated sound exceeds audibility threshold.
    if (!Path.bBelowAudibleThreshold && OutputVolume > KINDA_SMALL_NUMBER &&
        World->GetAudioDeviceRaw() != nullptr && Comp->Sound && !Comp->Sound->IsLooping())
    {
        const uint32 SubsystemId = GetUniqueID();
        const uint32 CompId = Comp->GetUniqueID();
        FAcousticSubsystemReflectionBookkeeping& Bookkeeping = GReflectionBookkeeping.FindOrAdd(SubsystemId);
        if (Bookkeeping.DispatchedSourceIds.Num() > 128)
        {
            Bookkeeping.DispatchedSourceIds.Empty();
        }
        if (!Bookkeeping.DispatchedSourceIds.Contains(CompId))
        {
            Bookkeeping.DispatchedSourceIds.Add(CompId);
            if ((WorldTime - Bookkeeping.LastReflectionDispatchTime) >= ReflectionDispatchCooldownSec &&
                Bookkeeping.ActiveScheduledCount < MaxScheduledReflections)
            {
                const FCollisionQueryParams Params = BuildAcousticTraceParams(Ignored);
                const TArray<FEarlyReflectionTap> Taps = BuildEarlyReflectionTaps(
                    *World, SourceLocation, EvalListenerLocation, CurrentEnvironment, Params, bHeadSubmerged);
                if (!Taps.IsEmpty())
                {
                    Bookkeeping.LastReflectionDispatchTime = WorldTime;
                    Bookkeeping.ActiveReflectionTimers.RemoveAll([](const FTimerHandle& H) { return !H.IsValid(); });

                    TWeakObjectPtr<UAcousticAudioSubsystem> WeakSub(this);
                    TWeakObjectPtr<UWorld> WeakWorld(World);
                    TWeakObjectPtr<USoundBase> WeakSound(Comp->Sound);
                    TWeakObjectPtr<USoundAttenuation> WeakAtten(GetAcousticAttenuation());
                    TWeakObjectPtr<USoundSubmixBase> WeakReverb(ReverbSubmixAsset);
                    const float ReflectionBaseGain = Entry.BaseVolume;
                    const float UnderwaterReflectionScale = Path.UnderwaterGainMultiplier;

                    for (const FEarlyReflectionTap& Tap : Taps)
                    {
                        if (Bookkeeping.ActiveScheduledCount >= MaxScheduledReflections)
                        {
                            break;
                        }
                        ++Bookkeeping.ActiveScheduledCount;
                        FTimerHandle Handle;
                        World->GetTimerManager().SetTimer(
                            Handle,
                            FTimerDelegate::CreateLambda(
                                [WeakSub, WeakWorld, WeakSound, WeakAtten, WeakReverb, Tap, SubsystemId, ReflectionBaseGain, UnderwaterReflectionScale]()
                                {
                                    if (FAcousticSubsystemReflectionBookkeeping* State = GReflectionBookkeeping.Find(SubsystemId))
                                    {
                                        State->ActiveScheduledCount = FMath::Max(0, State->ActiveScheduledCount - 1);
                                    }
                                    UAcousticAudioSubsystem* Sub = WeakSub.Get();
                                    UWorld* TargetWorld = WeakWorld.Get();
                                    USoundBase* SoundObj = WeakSound.Get();
                                    if (!IsValid(Sub) || !IsValid(TargetWorld) || TargetWorld->bIsTearingDown || !IsValid(SoundObj))
                                    {
                                        return;
                                    }
                                    const float EchoGain = FMath::Clamp(ReflectionBaseGain * Tap.Gain, 0.04f, 0.55f) *
                                        UAcousticAudioSubsystem::GetGlobalVolumeMultiplier() * UnderwaterReflectionScale;
                                    if (UAudioComponent* EchoComp = UGameplayStatics::SpawnSoundAtLocation(
                                        TargetWorld,
                                        SoundObj,
                                        Tap.VirtualImageLocation,
                                        FRotator::ZeroRotator,
                                        EchoGain,
                                        1.0f,
                                        0.0f,
                                        WeakAtten.Get(),
                                        nullptr,
                                        true))
                                    {
                                        EchoComp->ComponentTags.Add(AcousticReflectionVoiceTag);
                                        EchoComp->bIsUISound = false;
                                        EchoComp->bAllowSpatialization = true;
                                        EchoComp->bEnableLowPassFilter = true;
                                        EchoComp->LowPassFilterFrequency = Tap.CutoffHz;
                                        EchoComp->SetLowPassFilterEnabled(true);
                                        EchoComp->SetLowPassFilterFrequency(Tap.CutoffHz);
                                        if (USoundSubmixBase* Submix = WeakReverb.Get())
                                        {
                                            EchoComp->SetSubmixSend(Submix, Tap.ReverbSend);
                                        }
                                    }
                                }),
                            Tap.DelaySeconds,
                            false);
                        Bookkeeping.ActiveReflectionTimers.Add(Handle);
                    }
                }
            }
        }
    }
}
