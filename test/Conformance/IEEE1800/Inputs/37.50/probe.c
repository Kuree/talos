#include "sv_vpi_user.h"
#include <stdio.h>
static const char *str(PLI_INT32 prop, vpiHandle h) {
  const char *s = h ? vpi_get_str(prop, h) : 0;
  return s ? s : "null";
}
static void concurrent(const char *name) {
  vpiHandle a = vpi_handle_by_name(name, 0);
  printf("%s type=%s", name, str(vpiType, a));
  printf(" full=%s", str(vpiFullName, a));
  if (!a) {
    printf("\n");
    return;
  }
  printf(" inferred=%d", vpi_get(vpiIsClockInferred, a));
  printf(" event=%s", str(vpiDecompile, vpi_handle(vpiClockingEvent, a)));
  vpiHandle property = vpi_handle(vpiProperty, a);
  vpiHandle disable = property ? vpi_handle(vpiDisableCondition, property) : 0;
  printf(" disable=%s", str(vpiDecompile, disable));
  printf(" property=%s", str(vpiType, property));
  printf(" else=%s\n", str(vpiType, vpi_handle(vpiElseStmt, a)));
}
static void cover(const char *name) {
  vpiHandle a = vpi_handle_by_name(name, 0);
  printf("%s type=%s", name, str(vpiType, a));
  printf(" cover_sequence=%d\n", a ? vpi_get(vpiIsCoverSequence, a) : -1);
}
static void bound(void) {
  vpiHandle first = vpi_handle_by_name("top.bound_a", 0);
  vpiHandle second = vpi_handle_by_name("top.bound_b", 0);
  first = first ? vpi_handle(vpiProperty, first) : 0;
  second = second ? vpi_handle(vpiProperty, second) : 0;
  vpiHandle declaration = first ? vpi_handle(vpiPropertyDecl, first) : 0;
  vpiHandle definition =
      declaration ? vpi_handle(vpiPropertySpec, declaration) : 0;
  printf("bound type=%s", str(vpiType, first));
  printf(" declaration=%s", str(vpiName, declaration));
  printf(" first=%s",
         str(vpiName, first ? vpi_handle(vpiDisableCondition, first) : 0));
  printf(" second=%s",
         str(vpiName, second ? vpi_handle(vpiDisableCondition, second) : 0));
  printf(" distinct=%d",
         first && second && !vpi_compare_objects(first, second));
  printf(" definition_disable=%s\n",
         str(vpiType,
             definition ? vpi_handle(vpiDisableCondition, definition) : 0));
}
void probe(void) {
  concurrent("top.explicit_a");
  concurrent("top.inferred_a");
  cover("top.cov_s");
  cover("top.cov_p");
  bound();
}
