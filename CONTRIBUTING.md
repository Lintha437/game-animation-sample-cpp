# Contributing to GameAnimationSampleCpp

Thank you for contributing to **GameAnimationSampleCpp**. Please follow these guidelines when submitting changes:

## Workflow & Branching

- Follow **Git Flow**:
  - Start new work from `develop` on focused `feature/*` branches and merge back into `develop` with `--no-ff`.
  - Use `hotfix/*` branches from `main` for urgent fixes, merging back into both `main` and `develop`.
  - Release preparation happens on `release/<version>` branches from `develop`, which merge into `main` (tagged) and `develop`.
- Write concise, descriptive English commit messages and keep repository content and documentation in English.
- Never commit generated build artifacts (`Binaries/`, `Intermediate/`, `Saved/`, `DerivedDataCache/`, `.vs/`, `.sln`/`.slnx`) or locally imported third-party Epic sample content.

## Code & Asset Standards

- Follow Unreal Engine naming conventions (`PascalCase` for Unreal identifiers, `U`/`A`/`F`/`E`/`I` prefixes, and project-standard module boundaries).
- Keep reusable gameplay, movement, traversal, and acoustic logic in native C++, reserving Blueprints/AnimBPs/Choosers/StateTrees for animation graphs and designer-authored data.
- Document public C++ APIs, ownership, lifecycle, and invariants using Doxygen comments (`doxygen Doxyfile` treats warnings as errors).
- Use Git LFS for any committed `.uasset`, `.umap`, or `.ubulk` files (`git lfs lock` / `git lfs unlock` when coordinating binary edits).

## Verification Before Opening a PR

1. Build both `GameAnimationSampleCppEditor` and `GameAnimationSampleCpp` (`Win64 Development`).
2. Regenerate and verify Visual Studio project files (`./Scripts/GenerateVisualStudioProjects.ps1 -VerifyOnly`) whenever native source files, modules, or build rules change.
3. Run `python Scripts/validate_repository.py --project GameAnimSampleCpp` and `git lfs fsck --pointers HEAD`.
4. Run the Unreal Automation test suite (`GameAnimationSampleCpp+SampleLocomotion+AcousticPathTracing`) and verify affected levels or PIE flows where applicable.
