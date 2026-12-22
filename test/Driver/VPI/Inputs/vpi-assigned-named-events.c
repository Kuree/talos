#include "sv_vpi_user.h"
#include <stdio.h>

// vpi_get_str reuses one buffer, so each string is printed before the next.
static void list(const char *name) {
  vpiHandle scope = vpi_handle_by_name((PLI_BYTE8 *)name, NULL);
  int count = 0;
  printf("%s:\n", name);
  vpiHandle events = vpi_iterate(vpiNamedEvent, scope);
  for (vpiHandle event; events && (event = vpi_scan(events)); ++count) {
    vpiHandle owner = vpi_handle(vpiScope, event);
    printf("  %s", vpi_get_str(vpiFullName, event));
    printf(" scope=%s\n", owner ? vpi_get_str(vpiFullName, owner) : "null");
  }
  printf("  %d\n", count);
}

void walk(void) {
  list("top");
  list("top.g");
  list("top.i");
  list("shared::");
}

// CHECK: top:
// CHECK-DAG:   top.plain scope=top
// CHECK-DAG:   top.second scope=top
// CHECK-DAG:   top.first scope=top
// CHECK:   3
// CHECK-NEXT: top.g:
// CHECK-DAG:   top.g.second scope=top.g
// CHECK-DAG:   top.g.first scope=top.g
// CHECK:   2
// CHECK-NEXT: top.i:
// CHECK-DAG:   top.i.second scope=top.i
// CHECK-DAG:   top.i.first scope=top.i
// CHECK:   2
// CHECK-NEXT: shared:::
// CHECK-DAG:   shared::second scope=shared::
// CHECK-DAG:   shared::first scope=shared::
// CHECK:   2
// CHECK-NEXT: done
