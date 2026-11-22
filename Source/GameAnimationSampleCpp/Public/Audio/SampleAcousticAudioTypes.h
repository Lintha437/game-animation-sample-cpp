#pragma once

#include "CoreMinimal.h"
#include "SampleAcousticAudioTypes.generated.h"

/**
 * Acoustic environment metrics and synthesized reverberation parameters derived from client-side ray tracing.
 */
USTRUCT(BlueprintType)
struct GAMEANIMATIONSAMPLECPP_API FSampleAcousticEnvironmentState
{
    GENERATED_BODY()

    /** Fraction of acoustic probe rays intersecting surrounding world geometry [0..1]. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float EnclosureRatio = 0.0f;

    /** Fraction of upward/overhead probe rays hitting an overhead ceiling or roof [0..1]. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float CeilingEnclosureRatio = 0.0f;

    /** Weighted average acoustic path length across primary and specular bounce rays (cm). */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float MeanFreePathCm = 2500.0f;

    /** Synthesized late reverberation decay time (seconds). */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float DecayTimeSeconds = 0.40f;

    /** Early reflection gain multiplier applied to submix and active world reverb. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float ReflectionsGain = 0.08f;

    /** Delay from direct arrival to first early reflections (seconds). */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float ReflectionsDelay = 0.010f;

    /** Late reverb tail gain multiplier. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float LateGain = 0.12f;

    /** Delay from early reflections into diffuse late reverb tail (seconds). */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float LateDelay = 0.020f;

    /** Overall wet send/return level for environmental reverberation [0..1]. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float WetLevel = 0.08f;

    /** Echo density diffusion factor [0..1]. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float Diffusion = 0.42f;

    /** Modal density factor [0..1]. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float Density = 0.42f;

    /** High-frequency reflection retention factor [0..1]. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float GainHF = 0.70f;
};

/**
 * Per-source acoustic path-tracing evaluation combining direct occlusion, edge diffraction, and air absorption.
 */
USTRUCT(BlueprintType)
struct GAMEANIMATIONSAMPLECPP_API FSampleAcousticSourcePathResult
{
    GENERATED_BODY()

    /** World distance from sound source to local client listener (cm). */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float DistanceCm = 0.0f;

    /** Direct line-of-sight visibility between source and listener (1.0 = clear, 0.0 = blocked). */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float DirectVisibility = 1.0f;

    /** Fraction of lateral and overhead diffraction paths that clear occluding geometry [0..1]. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float DiffractionVisibility = 1.0f;

    /** Effective acoustic transmission gain multiplier applied to the sound source [0..1]. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float TransmissionGain = 1.0f;

    /** Effective low-pass filter cutoff frequency incorporating air absorption and wall occlusion (Hz). */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float LowPassCutoffHz = 20000.0f;

    /** Dynamic reverb submix send level accounting for distance, enclosure, and indirect diffraction [0..1]. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    float ReverbSendLevel = 0.14f;

    /** True when the acoustic trace completed against valid listener and source coordinates. */
    UPROPERTY(BlueprintReadOnly, Category = "Sample|Audio")
    bool bEvaluated = false;
};
