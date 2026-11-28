using UnrealBuildTool;

public class AcousticPathTracing : ModuleRules
{
    public AcousticPathTracing(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

        PublicDependencyModuleNames.AddRange(new[]
        {
            "Core",
            "CoreUObject",
            "Engine"
        });

        PrivateDependencyModuleNames.AddRange(new[]
        {
            "AudioMixer",
            "DeveloperSettings",
            "InputCore",
            "PhysicsCore",
            "Water"
        });
    }
}
