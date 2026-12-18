#include "sv_vpi_user.h"
#include <stdio.h>

// vpi_get_str reuses one buffer, so each string is printed before the next.
static void list(const char *name) {
  vpiHandle scope = vpi_handle_by_name((PLI_BYTE8 *)name, NULL);
  printf("%s: return=%s\n", name,
         vpi_handle(vpiReturn, scope) ? "handle" : "null");
  vpiHandle events = vpi_iterate(vpiNamedEvent, scope);
  for (vpiHandle event; events && (event = vpi_scan(events));) {
    vpiHandle owner = vpi_handle(vpiScope, event);
    printf("  %s", vpi_get_str(vpiName, event));
    printf(" full=%s", vpi_get_str(vpiFullName, event));
    printf(" auto=%d", vpi_get(vpiAutomatic, event));
    printf(" scope=%s\n", owner ? vpi_get_str(vpiFullName, owner) : "null");
  }
}

void walk(void) {
  list("top.pick");
  list("top.pick_auto");
  list("top.work");
  list("top.keep");
  list("top.both");
}

void put(const char *name) {
  vpiHandle event = vpi_handle_by_name((PLI_BYTE8 *)name, NULL);
  if (event)
    vpi_put_value(event, NULL, NULL, vpiNoDelay);
  printf("put %s %s\n", name, event ? "done" : "missing");
}

// CHECK: 1 1
// CHECK-NEXT: top.pick: return=null
// CHECK-NEXT:   pick full=top.pick.pick auto=0 scope=top.pick
// CHECK-NEXT: top.pick_auto: return=null
// CHECK-NEXT:   pick_auto full=top.pick_auto.pick_auto auto=1 scope=top.pick_auto
// CHECK-NEXT: top.work: return=null
// CHECK-NEXT:   local_ev full=top.work.local_ev auto=1 scope=top.work
// CHECK-NEXT: top.keep: return=null
// CHECK-NEXT:   kept full=top.keep.kept auto=0 scope=top.keep
// CHECK-NEXT: top.both: return=null
// CHECK-NEXT:   fresh full=top.both.fresh auto=1 scope=top.both
// CHECK-NEXT:   held full=top.both.held auto=0 scope=top.both
// CHECK-NEXT: put top.keep.kept done
// CHECK-NEXT: hits=1
// CHECK-NEXT: put top.pick.pick done
// CHECK-NEXT: hits=2
