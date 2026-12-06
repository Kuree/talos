#include "sv_vpi_user.h"
#include <stdio.h>

// Writes `text` in the given format to the object `name` names.
// IEEE 1800-2023 38.34: a put without delay returns NULL even when the flags
// carry vpiReturnEvent.
static void put_value(vpiHandle object, const char *name, const char *text,
                      PLI_INT32 format, PLI_INT32 flags) {
  s_vpi_value value = {format, {0}};
  value.value.str = (PLI_BYTE8 *)text;
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  vpiHandle event = vpi_put_value(object, &value, &time, flags);
  s_vpi_error_info info;
  PLI_INT32 level = vpi_chk_error(&info);
  printf("%s=%s: %s%s%s\n", name, text,
         level && info.message ? info.message : "written",
         event ? " and returned an event" : "",
         (flags == vpiForceFlag || flags == vpiReleaseFlag) &&
                 level == vpiNotice
             ? " (notice)"
             : "");
}

static void put(const char *name, const char *text, PLI_INT32 flags) {
  put_value(vpi_handle_by_name((PLI_BYTE8 *)name, NULL), name, text,
            vpiBinStrVal, flags);
}

static void put_string(const char *name, const char *text) {
  put_value(vpi_handle_by_name((PLI_BYTE8 *)name, NULL), name, text,
            vpiStringVal, vpiNoDelay);
}

static void reject_part_select_force(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle assigns = vpi_iterate(vpiContAssign, top);
  vpiHandle assign;
  while ((assign = vpi_scan(assigns))) {
    vpiHandle rhs = vpi_handle(vpiRhs, assign);
    if (vpi_get(vpiType, rhs) == vpiPartSelect) {
      vpi_release_handle(assigns);
      put_value(rhs, "top.vec[7:4]", "1", vpiBinStrVal, vpiForceFlag);
      put_value(rhs, "top.vec[7:4]", "1", vpiBinStrVal, vpiReleaseFlag);
      return;
    }
  }
}

void write_elements(void) {
  put("top.ints[1]", "101010", vpiNoDelay);
  put("top.mem[3]", "1x0z", vpiNoDelay);
  put("top.vec[2]", "1", vpiNoDelay | vpiReturnEvent);
  put("top.grid[1][0]", "0110", vpiNoDelay);
  put("top.packed_s.hi", "1111", vpiNoDelay);
  put("top.unpacked_s.a", "111", vpiNoDelay);
  put("top.tagged_u.word", "1", vpiNoDelay);
  put("top.ints[2]", "1", vpiForceFlag);
  put("top.ints[2]", "1", vpiReleaseFlag);
  put("top.vec[7]", "1", vpiForceFlag);
  put("top.vec[7]", "1", vpiReleaseFlag);
  reject_part_select_force();
  put("top.packed_s.lo", "1", vpiForceFlag);
  put("top.packed_s.lo", "1", vpiReleaseFlag);
  put("top.obj.items[0]", "1", vpiNoDelay);
  put("top.wide[1]", "1000000000000000000000000000000000000001", vpiNoDelay);
  put("top.mixed.a", "zx1", vpiNoDelay);
  put("top.mixed_p.a", "x1z0", vpiNoDelay);
  put("top.whole_int", "1z", vpiNoDelay | vpiReturnEvent);
  put_string("top.names[0]", "xy");
  put_string("top.name", "gh");
  put("top.names[0]", "1", vpiNoDelay);
  put("top.name", "1", vpiNoDelay);
  put("top.driven[3]", "1", vpiNoDelay);
  put("top.vec[1]", "1", vpiNoDelay);
}
