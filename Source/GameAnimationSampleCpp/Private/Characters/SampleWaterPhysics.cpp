// Copyright Epic Games, Inc. All Rights Reserved.

#include "Characters/SampleWaterPhysics.h"

#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "EnhancedInputComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PhysicsVolume.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputCoreTypes.h"
#include "Misc/ScopeRWLock.h"
#include "WaterBodyActor.h"
#include "WaterBodyComponent.h"
#include "WaterBodyTypes.h"
#include "WaterSplineComponent.h"

namespace
{
    struct FCachedWaterRegion
    {
        FBox2D BoundsXY = FBox2D(ForceInit);
        float SurfaceZ = 0.0f;
        float MaxDepthCm = 600.0f;
        bool bFromWaterBody = false;
        TArray<FVector2D> PolygonXY;
    };

    struct FWorldWaterSnapshot
    {
        double LastRefreshTimeSec = -100.0;
        int32 LastNonDefaultPhysicsVolumeCount = -1;
        bool bDirty = true;
        bool bSpawnHookInstalled = false;
        TArray<FCachedWaterRegion> Regions;
    };

    FRWLock GWaterCacheLock;
    TMap<uint32, FWorldWaterSnapshot> GWorldWaterCache;
    bool GWaterWorldCleanupHooked = false;

    bool IsPointInsidePolygon2D(const TArray<FVector2D>& Poly, const FVector2D& PointXY)
    {
        const int32 Count = Poly.Num();
        if (Count < 3)
        {
            return true;
        }

        bool bInside = false;
        for (int32 i = 0, j = Count - 1; i < Count; j = i++)
        {
            const FVector2D& A = Poly[i];
            const FVector2D& B = Poly[j];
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

    bool RefreshWorldWaterCacheOnGameThread(const UWorld& World)
    {
        check(IsInGameThread());
        const uint32 WorldId = World.GetUniqueID();
        const double NowSec = FPlatformTime::Seconds();
        const int32 PhysicsVolCount = World.GetNonDefaultPhysicsVolumeCount();

        {
            FReadScopeLock ReadLock(GWaterCacheLock);
            if (const FWorldWaterSnapshot* Existing = GWorldWaterCache.Find(WorldId))
            {
                const double IntervalSec = Existing->Regions.IsEmpty() ? 1.5 : 0.35;
                if (!Existing->bDirty &&
                    Existing->LastNonDefaultPhysicsVolumeCount == PhysicsVolCount &&
                    (NowSec - Existing->LastRefreshTimeSec) < IntervalSec)
                {
                    return !Existing->Regions.IsEmpty();
                }
            }
        }

        TArray<FCachedWaterRegion> NewRegions;

        if (PhysicsVolCount > 0)
        {
            for (TActorIterator<APhysicsVolume> It(&World); It; ++It)
            {
                const APhysicsVolume* Volume = *It;
                if (!Volume || !Volume->bWaterVolume)
                {
                    continue;
                }
                const FBox Box = Volume->GetBounds().GetBox();
                if (!Box.IsValid)
                {
                    continue;
                }
                FCachedWaterRegion Region;
                Region.BoundsXY = FBox2D(FVector2D(Box.Min.X, Box.Min.Y), FVector2D(Box.Max.X, Box.Max.Y));
                Region.SurfaceZ = static_cast<float>(Box.Max.Z);
                Region.MaxDepthCm = FMath::Max(100.0f, static_cast<float>(Box.Max.Z - Box.Min.Z));
                Region.bFromWaterBody = false;
                NewRegions.Add(MoveTemp(Region));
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
            const FBox Bounds = Comp->Bounds.GetBox();
            if (!Bounds.IsValid)
            {
                continue;
            }

            FCachedWaterRegion Region;
            Region.BoundsXY = FBox2D(
                FVector2D(Bounds.Min.X - 32.0, Bounds.Min.Y - 32.0),
                FVector2D(Bounds.Max.X + 32.0, Bounds.Max.Y + 32.0));
            Region.SurfaceZ = static_cast<float>(WaterBody->GetActorLocation().Z);
            Region.bFromWaterBody = true;

            const FVector ProbePoint(Bounds.GetCenter().X, Bounds.GetCenter().Y, Region.SurfaceZ - 10.0);
            const TValueOrError<FWaterBodyQueryResult, EWaterBodyQueryError> QueryResult =
                Comp->TryQueryWaterInfoClosestToWorldLocation(
                    ProbePoint,
                    EWaterBodyQueryFlags::ComputeLocation | EWaterBodyQueryFlags::ComputeDepth);
            if (QueryResult.HasValue())
            {
                const FWaterBodyQueryResult& Query = QueryResult.GetValue();
                Region.SurfaceZ = static_cast<float>(Query.GetWaterSurfaceLocation().Z);
                Region.MaxDepthCm = FMath::Max(Query.GetWaterSurfaceDepth(), 600.0f);
            }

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
                    Region.PolygonXY.Reserve(Count);
                    for (int32 i = 0; i < Count; ++i)
                    {
                        Region.PolygonXY.Add(FVector2D(PolyLine[i].X, PolyLine[i].Y));
                    }
                }
            }

            NewRegions.Add(MoveTemp(Region));
        }

        FWriteScopeLock WriteLock(GWaterCacheLock);
        if (!GWaterWorldCleanupHooked)
        {
            GWaterWorldCleanupHooked = true;
            FWorldDelegates::OnWorldCleanup.AddLambda([](UWorld* CleanedWorld, bool, bool)
            {
                if (CleanedWorld)
                {
                    FWriteScopeLock CleanupLock(GWaterCacheLock);
                    GWorldWaterCache.Remove(CleanedWorld->GetUniqueID());
                }
            });
        }
        FWorldWaterSnapshot& Entry = GWorldWaterCache.FindOrAdd(WorldId);
        if (!Entry.bSpawnHookInstalled)
        {
            Entry.bSpawnHookInstalled = true;
            const_cast<UWorld&>(World).AddOnActorSpawnedHandler(
                FOnActorSpawned::FDelegate::CreateLambda([WorldId](AActor* Spawned)
                {
                    if (Spawned && (Spawned->IsA<AWaterBody>() || Spawned->IsA<APhysicsVolume>()))
                    {
                        FWriteScopeLock DirtyLock(GWaterCacheLock);
                        if (FWorldWaterSnapshot* Found = GWorldWaterCache.Find(WorldId))
                        {
                            Found->bDirty = true;
                        }
                    }
                }));
        }
        Entry.LastRefreshTimeSec = NowSec;
        Entry.LastNonDefaultPhysicsVolumeCount = PhysicsVolCount;
        Entry.bDirty = false;
        Entry.Regions = MoveTemp(NewRegions);
        return !Entry.Regions.IsEmpty();
    }

    FVector ResolveActorHeadPointSafe(const AActor& Actor)
    {
        if (IsInGameThread())
        {
            if (const USkeletalMeshComponent* Mesh = Actor.FindComponentByClass<USkeletalMeshComponent>())
            {
                for (const FName SocketName : { FName(TEXT("head")), FName(TEXT("Head")), FName(TEXT("neck_01")) })
                {
                    if (Mesh->DoesSocketExist(SocketName))
                    {
                        return Mesh->GetSocketLocation(SocketName);
                    }
                }
            }
        }
        if (const UCapsuleComponent* Capsule = Actor.FindComponentByClass<UCapsuleComponent>())
        {
            return Capsule->GetComponentLocation() + FVector(0.0, 0.0, Capsule->GetScaledCapsuleHalfHeight() * 0.72);
        }
        return Actor.GetActorLocation() + FVector(0.0, 0.0, 65.0);
    }
}

bool SampleWaterPhysics::EvaluatePointInWater(
    const UWorld& World,
    const FVector& Point,
    float& OutWaterSurfaceZ,
    float& OutImmersionDepthCm,
    bool& OutFromWaterBody)
{
    if (IsInGameThread() && !RefreshWorldWaterCacheOnGameThread(World))
    {
        OutWaterSurfaceZ = 0.0f;
        OutImmersionDepthCm = 0.0f;
        OutFromWaterBody = false;
        return false;
    }

    bool bFound = false;
    float BestDepth = 0.0f;
    float BestSurfaceZ = 0.0f;
    bool bBestFromWaterBody = false;

    const FVector2D PointXY(Point.X, Point.Y);
    FReadScopeLock ReadLock(GWaterCacheLock);
    if (const FWorldWaterSnapshot* Snapshot = GWorldWaterCache.Find(World.GetUniqueID()))
    {
        for (const FCachedWaterRegion& Region : Snapshot->Regions)
        {
            if (!Region.BoundsXY.IsInside(PointXY))
            {
                continue;
            }
            if (Region.PolygonXY.Num() >= 3 && !IsPointInsidePolygon2D(Region.PolygonXY, PointXY))
            {
                continue;
            }
            const float DepthCm = Region.SurfaceZ - static_cast<float>(Point.Z);
            if (DepthCm <= 0.0f || DepthCm > Region.MaxDepthCm + 250.0f)
            {
                continue;
            }
            if (!bFound || DepthCm > BestDepth)
            {
                bFound = true;
                BestDepth = DepthCm;
                BestSurfaceZ = Region.SurfaceZ;
                bBestFromWaterBody = Region.bFromWaterBody;
            }
        }
    }

    OutWaterSurfaceZ = BestSurfaceZ;
    OutImmersionDepthCm = BestDepth;
    OutFromWaterBody = bBestFromWaterBody;
    return bFound;
}

bool SampleWaterPhysics::QueryActorWaterSubmersion(
    const AActor& Actor,
    FSampleWaterSubmersionState& OutState)
{
    OutState = FSampleWaterSubmersionState();
    const UWorld* World = Actor.GetWorld();
    if (!World)
    {
        return false;
    }
    if (IsInGameThread() && !RefreshWorldWaterCacheOnGameThread(*World))
    {
        return false;
    }

    const FVector CenterPoint = Actor.GetActorLocation();
    float CenterSurfaceZ = 0.0f;
    float CenterDepthCm = 0.0f;
    bool bCenterFromWaterBody = false;
    const bool bCenterSubmerged = EvaluatePointInWater(
        *World, CenterPoint, CenterSurfaceZ, CenterDepthCm, bCenterFromWaterBody);

    const FVector HeadPoint = ResolveActorHeadPointSafe(Actor);
    float HeadSurfaceZ = 0.0f;
    float HeadDepthCm = 0.0f;
    bool bHeadFromWaterBody = false;
    const bool bHeadSubmerged = EvaluatePointInWater(
        *World, HeadPoint, HeadSurfaceZ, HeadDepthCm, bHeadFromWaterBody);

    OutState.bInWater = bCenterSubmerged;
    OutState.bHeadSubmerged = bHeadSubmerged;
    OutState.bFromWaterBody = bCenterFromWaterBody || bHeadFromWaterBody;
    OutState.ImmersionDepthCm = CenterDepthCm;
    OutState.HeadImmersionDepthCm = HeadDepthCm;
    OutState.WaterSurfaceZ = bCenterSubmerged ? CenterSurfaceZ : (bHeadSubmerged ? HeadSurfaceZ : 0.0f);
    return OutState.bInWater;
}

float SampleWaterPhysics::ComputeSubmergedVerticalVelocity(
    float CurrentVelZ,
    float DeltaSeconds,
    float ImmersionDepthCm,
    bool bJumpHeld)
{
    const float SafeDelta = FMath::Clamp(DeltaSeconds, 0.0f, 0.1f);
    if (bJumpHeld)
    {
        // Cap ascent gracefully near the surface while allowing a slight breach for climbing onto rims or stairs.
        const float SurfaceCapScale = FMath::GetMappedRangeValueClamped(
            FVector2D(-8.0f, 22.0f),
            FVector2D(0.35f, 1.0f),
            ImmersionDepthCm);
        const float DesiredUpSpeed = UpwardFloatSpeedCmPerSec * SurfaceCapScale;
        return FMath::FInterpTo(CurrentVelZ, DesiredUpSpeed, SafeDelta, 8.5f);
    }

    // Damp rapid entry falls smoothly via water drag, then drift gently down under near-neutral negative buoyancy.
    const float InterpRate = CurrentVelZ < PassiveSinkSpeedCmPerSec - 25.0f ? 10.5f : 4.2f;
    return FMath::FInterpTo(CurrentVelZ, PassiveSinkSpeedCmPerSec, SafeDelta, InterpRate);
}

bool SampleWaterPhysics::IsJumpInputHeld(
    const APawn& Pawn,
    const TSoftObjectPtr<UInputAction>& JumpAction)
{
    if (!IsInGameThread())
    {
        return false;
    }
    if (const UEnhancedInputComponent* EnhancedInput = Cast<UEnhancedInputComponent>(Pawn.InputComponent))
    {
        if (const UInputAction* LoadedJump = JumpAction.Get() ? JumpAction.Get() : JumpAction.LoadSynchronous())
        {
            if (EnhancedInput->GetBoundActionValue(LoadedJump).Get<bool>())
            {
                return true;
            }
        }
    }
    if (const APlayerController* PC = Cast<APlayerController>(Pawn.GetController()))
    {
        return PC->IsInputKeyDown(EKeys::SpaceBar) || PC->IsInputKeyDown(EKeys::Gamepad_FaceButton_Bottom);
    }
    return false;
}
