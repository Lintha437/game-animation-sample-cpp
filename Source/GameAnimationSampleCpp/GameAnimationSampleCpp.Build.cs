using UnrealBuildTool;

public class GameAnimationSampleCpp : ModuleRules
{
    public GameAnimationSampleCpp(ReadOnlyTargetRules target) : base(target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "PoseSearch" });
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "AnimGraphRuntime", "AudioMixer", "DrawDebugLibrary", "EnhancedInput", "GameplayCameras", "GameplayTags", "InputCore", "Mover", "NetCore", "PhysicsControl" });
        PrivateDependencyModuleNames.AddRange(new[] { "AIModule", "GameplayInteractionsModule", "GameplayStateTreeModule", "GameplayTasks", "Landscape", "MediaAssets", "NavigationSystem", "SmartObjectsModule", "StateTreeModule", "UMG" });
    }
}
