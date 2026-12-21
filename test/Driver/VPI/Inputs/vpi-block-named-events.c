#include "sv_vpi_user.h"
#include <stdio.h>

// vpi_get_str reuses one buffer, so each string is printed before the next.
static void list(const char *name) {
  vpiHandle scope = vpi_handle_by_name((PLI_BYTE8 *)name, NULL);
  printf("%s:\n", name);
  vpiHandle events = vpi_iterate(vpiNamedEvent, scope);
  for (vpiHandle event; events && (event = vpi_scan(events));) {
    vpiHandle owner = vpi_handle(vpiScope, event);
    printf("  %s auto=%d", vpi_get_str(vpiName, event),
           vpi_get(vpiAutomatic, event));
    printf(" scope=%s\n", owner ? vpi_get_str(vpiFullName, owner) : "null");
  }
  vpiHandle arrays = vpi_iterate(vpiNamedEventArray, scope);
  for (vpiHandle array; arrays && (array = vpi_scan(arrays));) {
    vpiHandle element = vpi_handle_by_index(array, 1);
    vpiHandle owner = vpi_handle(vpiScope, element);
    printf("  array %s", vpi_get_str(vpiName, array));
    printf(" element scope=%s\n", vpi_get_str(vpiFullName, owner));
  }
}

void walk(void) {
  list("top");
  list("top.work");
  list("top.work.blk");
  list("top.work.blk.inner");
  list("top.ib");
  list("top.fk");
  list("top.C::method");
}

// CHECK: top:
// CHECK-NEXT:   me auto=0 scope=top
// CHECK-NEXT: top.work:
// CHECK-NEXT: top.work.blk:
// CHECK-NEXT:   local_ev auto=1 scope=top.work.blk
// CHECK-NEXT:   kept auto=0 scope=top.work.blk
// CHECK-NEXT:   idle auto=0 scope=top.work.blk
// CHECK-NEXT:   array arr element scope=top.work.blk
// CHECK-NEXT: top.work.blk.inner:
// CHECK-NEXT:   deep auto=0 scope=top.work.blk.inner
// CHECK-NEXT: top.ib:
// CHECK-NEXT:   first auto=0 scope=top.ib
// CHECK-NEXT: top.fk:
// CHECK-NEXT:   forked auto=0 scope=top.fk
// CHECK-NEXT: top.C::method:
// CHECK-NEXT:   held auto=0 scope=top.C::method
