#include "sv_vpi_user.h"

#include <stdio.h>

static void print_relation(vpiHandle object, int relation, int property) {
  vpiHandle target = vpi_handle(relation, object);
  const char *value = target ? vpi_get_str(property, target) : NULL;
  printf(" %s", value ? value : "null");
  if (target)
    vpi_free_object(target);
}

void inspect_virtual(void) {
  vpiHandle variable = vpi_handle_by_name("top.v", NULL);
  vpiHandle type = vpi_handle(vpiTypespec, variable);
  print_relation(variable, vpiExpr, vpiFullName);
  print_relation(variable, vpiActual, vpiFullName);
  const char *def = vpi_get_str(vpiDefName, type);
  printf(" %s\n", def ? def : "null");
  vpi_free_object(type);
  vpi_free_object(variable);

  variable = vpi_handle_by_name("top.w", NULL);
  type = vpi_handle(vpiTypespec, variable);
  def = vpi_get_str(vpiDefName, type);
  printf(" %s", def ? def : "null");
  print_relation(type, vpiParent, vpiDefName);
  puts("");
  vpi_free_object(type);
  vpi_free_object(variable);
}
