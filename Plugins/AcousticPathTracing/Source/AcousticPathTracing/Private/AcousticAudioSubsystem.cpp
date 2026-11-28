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
    constexpr float DefaultMinAudibleAmplitudeThreshold = 0.003f;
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

    bool IsPointInsideWaterSpline2D(const UWaterSplineComponent& Spline, const FVector2D& PointXY)
    {
        TArray<FVector> PolyLineVertices;
        Spline.ConvertSplineToPolyLine(ESplineCoordinateSpace::World, 2500.0f, PolyLineVertices);
        if (PolyLineVertices.Num() < 3)
        {
            return false;
        }

        const int32 Count = PolyLineVertices.Num() > 1 && PolyLineVertices[0].Equals(PolyLineVertices.Last(), 1.0)
            ? PolyLineVertices.Num() - 1
            : PolyLineVertices.Num();
        if (Count < 3)
        {
            return false;
        }

        bool bInside = false;
        for (int32 i = 0, j = Count - 1; i < Count; j = i++)
        {
            const FVector& A = PolyLineVertices[i];
            const FVector& B = PolyLineVertices[j];
            const bool bCrossesY = (A.Y > PointXY.Y) != (B.Y > PointXY.Y);
            if (bCrossesY)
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

    bool EvaluateWaterBodySubmersion(
        const AWaterBody& WaterBody,
        const FVector& Point,
        float& OutSurfaceZ,
        float& OutImmersionDepthCm)
    {
        const UWaterBodyComponent* Comp = WaterBody.GetWaterBodyComponent();
        if (!Comp || !Comp->IsRegistered())
        {
            return false;
        }

        const FBox Bounds = Comp->Bounds.GetBox();
        if (!Bounds.IsValid ||
            Point.X < Bounds.Min.X - 32.0 || Point.X > Bounds.Max.X + 32.0 ||
            Point.Y < Bounds.Min.Y - 32.0 || Point.Y > Bounds.Max.Y + 32.0)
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

        const UWaterSplineComponent* Spline = WaterBody.GetWaterSpline();
        if (Spline && Spline->IsClosedLoop() && Spline->GetNumberOfSplinePoints() >= 3)
        {
            if (!IsPointInsideWaterSpline2D(*Spline, FVector2D(Point.X, Point.Y)))
            {
                return false;
            }
        }

        OutSurfaceZ = static_cast<float>(Query.GetWaterSurfaceLocation().Z);
        OutImmersionDepthCm = Query.GetImmersionDepth();
        const float MaxDepthCm = FMath::Max(Query.GetWaterSurfaceDepth(), 600.0f);
        return OutImmersionDepthCm <= MaxDepthCm + 250.0f;
    }

    bool IsPointInWaterVolume(const UWorld& World, const FVector& Point)
    {
        float DummySurfaceZ = 0.0f;
        float DummyDepth = 0.0f;
        return UAcousticAudioSubsystem::EvaluateWaterSubmersionAtPoint(World, Point, DummySurfaceZ, DummyDepth);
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
        if (World.GetNonDefaultPhysicsVolumeCount() > 0)
        {
            for (TActorIterator<APhysicsVolume> It(&World); It; ++It)
            {
                const APhysicsVolume* Volume = *It;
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
        }
        for (TActorIterator<AWaterBody> It(&World); It; ++It)
        {
            const AWaterBody* WaterBody = *It;
            const UWaterBodyComponent* Comp = WaterBody ? WaterBody->GetWaterBodyComponent() : nullptr;
            if (!Comp || !Comp->IsRegistered())
            {
                continue;
            }
            const float SurfaceZ = Comp->GetConstantSurfaceZ();
            const double Dz = End.Z - Start.Z;
            if (FMath::Abs(Dz) > KINDA_SMALL_NUMBER)
            {
                const double T = (static_cast<double>(SurfaceZ) - Start.Z) / Dz;
                if (T > 0.0 && T <= 1.0)
                {
                    const FVector IntersectPt = FMath::Lerp(Start, End, T);
                    float QuerySurfaceZ = SurfaceZ;
                    float DummyDepth = 0.0f;
                    if (EvaluateWaterBodySubmersion(*WaterBody, IntersectPt - FVector(0.0, 0.0, 2.0), QuerySurfaceZ, DummyDepth))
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
        int32& OutAirLiquidInterfaceCount)
    {
        const float TotalDistanceCm = static_cast<float>((End - Start).Size());
        if (TotalDistanceCm <= 1.0f)
        {
            OutTransmissionGain = 1.0f;
            OutLowPassCutoffHz = 20000.0f;
            OutSolidBarrierCount = 0;
            OutLiquidPathCm = 0.0f;
            OutAirLiquidInterfaceCount = 0;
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
                const float Density = PhysMat ? FMath::Max(0.25f, PhysMat->Density) : 2.4f;
                SolidThicknessCm += BarrierThickness;
                WeightedDensitySum += Density * BarrierThickness;
                ++SolidBarriers;
            }
        }

        // Measure traversed path inside UE5 water volumes, UE5 WaterBodies, and air<->liquid boundary crossings.
        float VolumeLiquidCm = 0.0f;
        int32 VolumeInterfaces = 0;
        if (World.GetNonDefaultPhysicsVolumeCount() > 0)
        {
            for (TActorIterator<APhysicsVolume> It(&World); It; ++It)
            {
                const APhysicsVolume* Volume = *It;
                if (!Volume || !Volume->bWaterVolume)
                {
                    continue;
                }
                const bool bStartInside = Volume->EncompassesPoint(Start);
                const bool bEndInside = Volume->EncompassesPoint(End);
                if (bStartInside && bEndInside)
                {
                    VolumeLiquidCm += TotalDistanceCm;
                }
                else if (UBrushComponent* Brush = Volume->GetBrushComponent())
                {
                    FHitResult EnterHit;
                    FHitResult LeaveHit;
                    const bool bHitForward = Brush->LineTraceComponent(EnterHit, Start, End, Params);
                    const bool bHitReverse = Brush->LineTraceComponent(LeaveHit, End, Start, Params);
                    if (bStartInside != bEndInside)
                    {
                        ++VolumeInterfaces;
                        if (bStartInside && bHitReverse)
                        {
                            VolumeLiquidCm += static_cast<float>((LeaveHit.ImpactPoint - Start).Size());
                        }
                        else if (bEndInside && bHitForward)
                        {
                            VolumeLiquidCm += static_cast<float>((End - EnterHit.ImpactPoint).Size());
                        }
                        else
                        {
                            VolumeLiquidCm += TotalDistanceCm * 0.5f;
                        }
                    }
                    else if (bHitForward && bHitReverse)
                    {
                        VolumeInterfaces += 2;
                        VolumeLiquidCm += FMath::Max(0.0f, static_cast<float>((LeaveHit.ImpactPoint - EnterHit.ImpactPoint).Size()));
                    }
                }
            }
        }

        // Also evaluate UE5 WaterBody actors (Lake / Custom / Ocean / River) along the segment.
        for (TActorIterator<AWaterBody> It(&World); It; ++It)
        {
            const AWaterBody* WaterBody = *It;
            if (!WaterBody)
            {
                continue;
            }
            float StartSurfaceZ = 0.0f;
            float StartDepth = 0.0f;
            float EndSurfaceZ = 0.0f;
            float EndDepth = 0.0f;
            const bool bStartSub = EvaluateWaterBodySubmersion(*WaterBody, Start, StartSurfaceZ, StartDepth);
            const bool bEndSub = EvaluateWaterBodySubmersion(*WaterBody, End, EndSurfaceZ, EndDepth);

            if (bStartSub && bEndSub)
            {
                VolumeLiquidCm += TotalDistanceCm;
            }
            else if (bStartSub != bEndSub)
            {
                ++VolumeInterfaces;
                const float SurfaceZ = bEndSub ? EndSurfaceZ : StartSurfaceZ;
                const double Dz = End.Z - Start.Z;
                float SubFrac = 0.5f;
                if (FMath::Abs(Dz) > KINDA_SMALL_NUMBER)
                {
                    const double T = FMath::Clamp((static_cast<double>(SurfaceZ) - Start.Z) / Dz, 0.0, 1.0);
                    SubFrac = bEndSub ? static_cast<float>(1.0 - T) : static_cast<float>(T);
                }
                VolumeLiquidCm += TotalDistanceCm * FMath::Clamp(SubFrac, 0.05f, 0.95f);
            }
            else
            {
                const FVector MidPt = (Start + End) * 0.5;
                float MidSurfaceZ = 0.0f;
                float MidDepth = 0.0f;
                if (EvaluateWaterBodySubmersion(*WaterBody, MidPt, MidSurfaceZ, MidDepth))
                {
                    VolumeInterfaces += 2;
                    VolumeLiquidCm += TotalDistanceCm * 0.4f;
                }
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
            OutLowPassCutoffHz);
    }

    void EvaluateAirDetourPaths(
        const UWorld& World,
        const FVector& SourceTraceOrigin,
        const FVector& ListenerLocation,
        const FCollisionQueryParams& Params,
        float DirectDistanceCm,
        bool& OutHasOpenAirPath,
        float& OutOpenPathFraction,
        float& OutBestDetourRatio)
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

        for (const FVector& Probe : SingleHopProbes)
        {
            if (!IsBlockedByWorldGeometry(World, SourceTraceOrigin, Probe, Params) &&
                !IsBlockedByWorldGeometry(World, Probe, ListenerLocation, Params))
            {
                ++ClearPaths;
                const float PathLen = static_cast<float>(
                    (Probe - SourceTraceOrigin).Size() + (ListenerLocation - Probe).Size());
                BestDetourLengthCm = FMath::Min(BestDetourLengthCm, PathLen);
            }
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
            if (!IsBlockedByWorldGeometry(World, SourceTraceOrigin, P1, Params) &&
                !IsBlockedByWorldGeometry(World, P1, P2, Params) &&
                !IsBlockedByWorldGeometry(World, P2, ListenerLocation, Params))
            {
                ++ClearPaths;
                const float PathLen = static_cast<float>(
                    (P1 - SourceTraceOrigin).Size() + (P2 - P1).Size() + (ListenerLocation - P2).Size());
                BestDetourLengthCm = FMath::Min(BestDetourLengthCm, PathLen);
            }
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
        const FVector SourceOrigin = SourceLocation + FVector(0.0, 0.0, 30.0);
        const bool bSubmerged = bListenerSubmerged || IsPointInWaterVolume(World, ListenerLocation) || IsPointInWaterVolume(World, SourceOrigin);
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
                ReturnGain, ReturnCutoffHz, ReturnBarriers, ReturnLiquidCm, ReturnInterfaces);

            const float OutboundMediumLoss = bSubmerged
                ? FMath::Exp(-0.00075f * Hit.Distance)
                : FMath::Exp(-0.00014f * Hit.Distance);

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
    InOutSettings.LPFRadiusMin = 250.0f;
    InOutSettings.LPFRadiusMax = 4500.0f;
    InOutSettings.LPFFrequencyAtMin = 20000.0f;
    InOutSettings.LPFFrequencyAtMax = 1800.0f;
    InOutSettings.bEnableLogFrequencyScaling = true;

    InOutSettings.bEnableOcclusion = true;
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
        OutReflectionGain = FMath::Clamp(GeometricSpread * 0.44f, 0.12f, 0.36f);
        OutLowPassCutoffHz = FMath::Clamp(720.0f - (TotalReflectedPathCm * 0.08f), 420.0f, 680.0f);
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
        OutLowPassCutoffHz = FMath::Clamp(MaterialBrightness - (TotalReflectedPathCm * 0.65f), 1100.0f, 4600.0f);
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
    float& OutLowPassCutoffHz)
{
    const float SafeDistCm = FMath::Max(0.0f, TotalDistanceCm);
    const float ClampedLiquidCm = FMath::Clamp(LiquidPathCm, 0.0f, SafeDistCm);
    const float AirDistCm = FMath::Max(0.0f, SafeDistCm - ClampedLiquidCm);

    const float AirMediumGain = FMath::Exp(-0.00014f * AirDistCm);
    const float LiquidMediumGain = FMath::Exp(-0.00090f * ClampedLiquidCm);

    const float BoundaryGain = AirLiquidInterfaceCount > 0
        ? FMath::Pow(0.28f, static_cast<float>(FMath::Min(AirLiquidInterfaceCount, 4)))
        : 1.0f;

    float SolidGain = 1.0f;
    float SolidCutoffHz = 20000.0f;
    if (SolidBarrierCount > 0 && SolidThicknessCm > 0.0f)
    {
        const float SurfaceMassKgPerM2 = FMath::Max(1.0f, 10.0f * FMath::Max(0.2f, SolidAverageDensity) * SolidThicknessCm);
        const float ChiMassLaw = SurfaceMassKgPerM2 / 35.0f;
        const float MassLawFactor = 1.0f / FMath::Sqrt(1.0f + ChiMassLaw * ChiMassLaw);
        const float SolidInternalDamping = FMath::Exp(-0.012f * SolidThicknessCm);
        const float ImpedanceJump = FMath::Pow(0.55f, static_cast<float>(FMath::Min(SolidBarrierCount, 4)));
        SolidGain = FMath::Clamp(ImpedanceJump * MassLawFactor * SolidInternalDamping, 0.04f, 0.85f);

        SolidCutoffHz = FMath::Clamp(
            5500.0f / (1.0f + 0.055f * FMath::Max(0.2f, SolidAverageDensity) * SolidThicknessCm),
            480.0f,
            9500.0f);
    }

    const float AirCutoffHz = FMath::GetMappedRangeValueClamped(
        FVector2D(250.0f, 4500.0f),
        FVector2D(20000.0f, 1800.0f),
        AirDistCm);

    float LiquidCutoffHz = 20000.0f;
    if (ClampedLiquidCm > 1.0f || AirLiquidInterfaceCount > 0)
    {
        // Depth-progressive underwater muffle: crossing air->water to submerged ears sharply cuts highs down to ~420 Hz.
        const float ImmersionFraction = FMath::Clamp(ClampedLiquidCm / 40.0f, 0.0f, 1.0f);
        const float InterfaceStartHz = AirLiquidInterfaceCount > 0 ? 1050.0f : 560.0f;
        LiquidCutoffHz = FMath::Clamp(
            FMath::Lerp(InterfaceStartHz, 420.0f, ImmersionFraction),
            400.0f,
            1800.0f);
    }

    OutTransmissionGain = FMath::Clamp(AirMediumGain * LiquidMediumGain * BoundaryGain * SolidGain, 0.0f, 1.0f);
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
    bool bSubmerged = false;
    float BestDepth = 0.0f;
    float BestSurfaceZ = 0.0f;

    if (World.GetNonDefaultPhysicsVolumeCount() > 0)
    {
        for (TActorIterator<APhysicsVolume> It(&World); It; ++It)
        {
            const APhysicsVolume* Volume = *It;
            if (Volume && Volume->bWaterVolume && Volume->EncompassesPoint(Point))
            {
                const FBox Box = Volume->GetBounds().GetBox();
                const float SurfaceZ = static_cast<float>(Box.Max.Z);
                const float DepthCm = FMath::Max(0.1f, SurfaceZ - static_cast<float>(Point.Z));
                if (!bSubmerged || DepthCm > BestDepth)
                {
                    bSubmerged = true;
                    BestDepth = DepthCm;
                    BestSurfaceZ = SurfaceZ;
                }
            }
        }
    }

    for (TActorIterator<AWaterBody> It(&World); It; ++It)
    {
        const AWaterBody* WaterBody = *It;
        float CandidateSurfaceZ = 0.0f;
        float CandidateDepth = 0.0f;
        if (WaterBody && EvaluateWaterBodySubmersion(*WaterBody, Point, CandidateSurfaceZ, CandidateDepth))
        {
            if (!bSubmerged || CandidateDepth > BestDepth)
            {
                bSubmerged = true;
                BestDepth = CandidateDepth;
                BestSurfaceZ = CandidateSurfaceZ;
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

    if (Result.DistanceCm < 25.0f && !bListenerSubmerged)
    {
        Result.DirectVisibility = 1.0f;
        Result.DiffractionVisibility = 1.0f;
        Result.TransmissionGain = 1.0f;
        Result.LowPassCutoffHz = 20000.0f;
        Result.EffectivePropagatedAmplitude = FMath::Max(0.0f, SourceBaseVolume);
        Result.ReverbSendLevel = FMath::Clamp(0.12f + Environment.EnclosureRatio * 0.25f, 0.08f, 0.65f);
        return Result;
    }

    const FVector SourceTraceOrigin = SourceLocation + FVector(0.0, 0.0, 20.0);
    const FCollisionQueryParams Params = BuildAcousticTraceParams(IgnoredActors);

    float SegmentGain = 1.0f;
    float SegmentCutoffHz = 20000.0f;
    int32 SolidBarriers = 0;
    float LiquidPathCm = 0.0f;
    int32 AirLiquidInterfaces = 0;
    TraceWorldSegmentTransmission(
        World, SourceTraceOrigin, ListenerLocation, Params,
        SegmentGain, SegmentCutoffHz, SolidBarriers, LiquidPathCm, AirLiquidInterfaces);

    // Ensure submerged pawn head reception always models air->liquid interface & submerged ear filtering if trace grazed surface.
    float ListenerSurfaceZ = 0.0f;
    float ListenerDepthCm = 0.0f;
    const bool bEndpointInWater = bListenerSubmerged ||
        EvaluateWaterSubmersionAtPoint(World, ListenerLocation, ListenerSurfaceZ, ListenerDepthCm);
    if (bEndpointInWater && LiquidPathCm < 1.0f)
    {
        float SourceSurfaceZ = 0.0f;
        float SourceDepthCm = 0.0f;
        const bool bSourceInWater = EvaluateWaterSubmersionAtPoint(World, SourceTraceOrigin, SourceSurfaceZ, SourceDepthCm);
        LiquidPathCm = FMath::Max(LiquidPathCm, FMath::Max(ListenerDepthCm, 18.0f));
        if (!bSourceInWater)
        {
            AirLiquidInterfaces = FMath::Max(AirLiquidInterfaces, 1);
        }
        EvaluateSegmentTransmissionPhysics(
            FMath::Max(25.0f, Result.DistanceCm),
            0.0f,
            2.4f,
            SolidBarriers,
            LiquidPathCm,
            AirLiquidInterfaces,
            SegmentGain,
            SegmentCutoffHz);
    }

    Result.LiquidPathCm = LiquidPathCm;
    Result.AirLiquidInterfaceCount = AirLiquidInterfaces;

    const bool bDirectBlocked = SolidBarriers > 0;
    const bool bMediumAltered = LiquidPathCm > 1.0f || AirLiquidInterfaces > 0 || bEndpointInWater;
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
        const float PreDiffractionAmplitude = SafeSourceVol * SpreadingGain * FMath::Max(SegmentGain, 0.55f);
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
            EvaluateAirDetourPaths(
                World, SourceTraceOrigin, ListenerLocation, Params, Result.DistanceCm,
                bOpenAirPath, OpenPathFraction, BestDetourRatio);

            Result.bHasOpenAirPath = bOpenAirPath;
            Result.BestAirDetourRatio = BestDetourRatio;

            if (bOpenAirPath)
            {
                // Partial obstacle: open air propagation remains available around/over the barrier -> smaller attenuation.
                Result.DiffractionVisibility = FMath::Clamp(FMath::Max(OpenPathFraction, 0.35f), 0.0f, 1.0f);
                const float StretchFactor = FMath::Pow(1.0f / FMath::Clamp(BestDetourRatio, 1.0f, 4.0f), 0.50f);
                float AirDetourGain = FMath::Clamp(
                    StretchFactor * FMath::Lerp(0.56f, 0.86f, OpenPathFraction),
                    0.46f,
                    0.86f);
                if (bEndpointInWater || LiquidPathCm > 1.0f || AirLiquidInterfaces > 0)
                {
                    float MediumOnlyGain = 1.0f;
                    float MediumOnlyCutoff = 20000.0f;
                    EvaluateSegmentTransmissionPhysics(
                        Result.DistanceCm, 0.0f, 2.4f, 0, LiquidPathCm, AirLiquidInterfaces,
                        MediumOnlyGain, MediumOnlyCutoff);
                    AirDetourGain *= MediumOnlyGain;
                }
                Result.TransmissionGain = FMath::Clamp(FMath::Max(SegmentGain, AirDetourGain), 0.0f, 0.90f);
                Result.LowPassCutoffHz = FMath::Lerp(3200.0f, 8400.0f, OpenPathFraction);
            }
            else
            {
                // Complete obstacle with no air path anywhere -> heavy solid Mass-Law attenuation and muffling.
                Result.DiffractionVisibility = 0.0f;
                Result.TransmissionGain = SegmentGain;
                Result.LowPassCutoffHz = SegmentCutoffHz;
            }
        }
    }

    if (bEndpointInWater)
    {
        const float MaxUnderwaterCutoff = FMath::Lerp(680.0f, 440.0f, FMath::Clamp(ListenerDepthCm / 45.0f, 0.0f, 1.0f));
        Result.LowPassCutoffHz = FMath::Min(Result.LowPassCutoffHz, MaxUnderwaterCutoff);
    }

    Result.EffectivePropagatedAmplitude = SafeSourceVol * SpreadingGain * Result.TransmissionGain;
    if (Result.EffectivePropagatedAmplitude <= MinThreshold)
    {
        Result.bBelowAudibleThreshold = true;
        Result.TransmissionGain = 0.0f;
    }
    else if (Result.EffectivePropagatedAmplitude < MinThreshold * 2.0f)
    {
        const float Taper = FMath::SmoothStep(MinThreshold, MinThreshold * 2.0f, Result.EffectivePropagatedAmplitude);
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
        TargetEnvironment.GainHF = 0.14f;
        TargetEnvironment.DecayTimeSeconds = FMath::Max(TargetEnvironment.DecayTimeSeconds, 2.05f);
        TargetEnvironment.WetLevel = FMath::Clamp(TargetEnvironment.WetLevel + 0.30f, 0.42f, 0.74f);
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
    if (DirectDistanceCm > MaxTraceCm && CoarseAmplitude <= GetMinAudibleAmplitudeThreshold())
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

    const float InterpAlpha = bForceImmediate ? 1.0f : FMath::Clamp(DeltaTime * 12.0f, 0.25f, 1.0f);
    Entry.CurrentGain = FMath::Lerp(Entry.CurrentGain, Path.TransmissionGain, InterpAlpha);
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
                                [WeakSub, WeakWorld, WeakSound, WeakAtten, WeakReverb, Tap, SubsystemId, ReflectionBaseGain]()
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
                                        UAcousticAudioSubsystem::GetGlobalVolumeMultiplier();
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
