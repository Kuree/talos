#include "sv_vpi_user.h"
#include <stdio.h>

void inspect_class_defs(void) {
  vpiHandle instance = vpi_handle_by_name("top.left", NULL);
  vpiHandle classes = vpi_iterate(vpiClassDefn, instance);
  vpiHandle definition;
  while (classes && (definition = vpi_scan(classes))) {
    vpiHandle owner = vpi_handle(vpiInstance, definition);
    printf("%s virtual=%d same instance=%d\n", vpi_get_str(vpiName, definition),
           vpi_get(vpiVirtual, definition),
           owner && vpi_compare_objects(owner, instance));
    if (owner)
      vpi_free_object(owner);
    vpi_free_object(definition);
  }
  if (instance)
    vpi_free_object(instance);
}
