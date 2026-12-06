//===- LegacyPLI.cpp - IEEE 1364 PLI simulation control --------------------===//

#include <stdint.h>

#include "veriuser.h"
#include "vpi_user.h"

#if defined(_WIN32)
#define TALOS_LEGACY_PLI_EXPORT
#else
#define TALOS_LEGACY_PLI_EXPORT __attribute__((visibility("default")))
#endif

extern "C" TALOS_LEGACY_PLI_EXPORT int tf_dofinish(void) {
  return vpi_control(vpiFinish, 1);
}

extern "C" TALOS_LEGACY_PLI_EXPORT int tf_dostop(void) {
  return vpi_control(vpiStop, 1);
}
