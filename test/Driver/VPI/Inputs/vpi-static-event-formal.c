#include "sv_vpi_user.h"
#include "vpi_user.h"

static void list(char *scope, char *name, PLI_INT32 kind) {
  vpiHandle object, objects = vpi_iterate(kind, vpi_handle_by_name(scope, 0));
  vpi_printf("%s %s:", scope, name);
  while (objects && (object = vpi_scan(objects)))
    vpi_printf(" %s", vpi_get_str(vpiName, object));
  vpi_printf("\n");
}

void walk(void) {
  // CHECK: top event: declared{{$}}
  list("top", "event", vpiNamedEvent);
  // CHECK-NEXT: top.work event:{{( formal| kept){2}$}}
  list("top.work", "event", vpiNamedEvent);
  // CHECK-NEXT: top.work array: pair{{$}}
  list("top.work", "array", vpiNamedEventArray);
  // CHECK-NEXT: top.work io: formal pair number{{$}}
  list("top.work", "io", vpiIODecl);
  // CHECK-NEXT: scope top.work
  vpiHandle formal = vpi_handle_by_name("top.work.formal", 0);
  vpi_printf("scope %s\n", vpi_get_str(vpiFullName, vpi_handle(vpiScope, formal)));
}
