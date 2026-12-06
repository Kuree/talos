//===- LegacyPLI.cpp - IEEE 1364 PLI simulation control --------------------===//

#include <stdint.h>

#if defined(_WIN32)
// vpi_control is defined in the same static runtime archive.
#define PLI_DLLISPEC
#define PLI_DLLESPEC
#define TALOS_LEGACY_PLI_EXPORT
#else
#define TALOS_LEGACY_PLI_EXPORT __attribute__((visibility("default")))
#endif

#include "veriuser.h"
#include "vpi_user.h"

extern "C" TALOS_LEGACY_PLI_EXPORT int tf_dofinish(void) {
  return vpi_control(vpiFinish, 1);
}

extern "C" TALOS_LEGACY_PLI_EXPORT int tf_dostop(void) {
  return vpi_control(vpiStop, 1);
}
