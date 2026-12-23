#include "sv_vpi_user.h"
#include <stdio.h>

static const char *name(vpiHandle object) {
  return object ? vpi_get_str(vpiFullName, object) : "none";
}

static void list(vpiHandle scope, PLI_INT32 methods) {
  vpiHandle methodIterator = vpi_iterate(methods, scope), method, event;
  while (methodIterator && (method = vpi_scan(methodIterator))) {
    vpiHandle events = vpi_iterate(vpiNamedEvent, method);
    while (events && (event = vpi_scan(events))) {
      printf("%s", name(event));
      printf(" scope %s", name(vpi_handle(vpiScope, event)));
      printf(" module %s\n", name(vpi_handle(vpiModule, event)));
    }
  }
}

void walk(void) {
  vpiHandle top = vpi_handle_by_name((PLI_BYTE8 *)"top", NULL);
  vpiHandle classes = vpi_iterate(vpiClassDefn, top), definition;
  while (classes && (definition = vpi_scan(classes)))
    list(definition, vpiMethods);
  list(top, vpiTaskFunc);
  fflush(stdout);
}
