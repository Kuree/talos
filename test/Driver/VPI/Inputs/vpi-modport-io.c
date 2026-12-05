#include "sv_vpi_user.h"

#include <stdio.h>

void inspect_views(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle interfaces = vpi_iterate(vpiInterface, top);
  vpiHandle instance = vpi_scan(interfaces);
  printf("interface %s\n", vpi_get_str(vpiFullName, instance));
  vpiHandle modports = vpi_iterate(vpiModport, instance);
  vpiHandle view;
  while ((view = vpi_scan(modports))) {
    printf("view %s\n", vpi_get_str(vpiName, view));
    vpiHandle entries = vpi_iterate(vpiIODecl, view);
    vpiHandle io;
    while ((io = vpi_scan(entries))) {
      printf("  %s ", vpi_get_str(vpiName, view));
      printf("%s direction=%d", vpi_get_str(vpiName, io),
             vpi_get(vpiDirection, io));
      vpiHandle owner = vpi_handle(vpiModport, io);
      vpiHandle signal = vpi_handle(vpiExpr, io);
      printf(" owner=%s",
             owner && vpi_compare_objects(view, owner) ? "same" : "other");
      printf(" signal=%s\n", signal ? vpi_get_str(vpiFullName, signal) : "null");
      if (signal)
        vpi_free_object(signal);
      if (owner)
        vpi_free_object(owner);
      vpi_free_object(io);
    }
    vpi_free_object(view);
  }
  vpi_free_object(instance);
  vpi_scan(interfaces);
  vpi_free_object(top);
}
