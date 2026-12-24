# Native generators and every target SDK must use the same release.
# At each update, check whether the LLVM bug that kNoSelectToBranchOption in
# tools/driver/TargetBackend.h works around is still there.
set(TALOS_LLVM_VERSION "23.1.6")
