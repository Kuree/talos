#include "sv_vpi_user.h"
#include <stdio.h>
static const char *str(PLI_INT32 prop, vpiHandle h) {
  const char *s = h ? vpi_get_str(prop, h) : 0;
  return s ? s : "null";
}
static void print_expression(vpiHandle expr) {
  if (expr && vpi_get(vpiType, expr) == vpiConstant) {
    s_vpi_value value = {.format = vpiIntVal};
    vpi_get_value(expr, &value);
    printf("%d", value.value.integer);
  } else {
    printf("%s", str(vpiDecompile, expr));
  }
}
static void named_arguments(void) {
  vpiHandle qa = vpi_handle_by_name("top.qa", 0);
  vpiHandle call = qa ? vpi_handle(vpiProperty, qa) : 0;
  vpiHandle decl = call ? vpi_handle(vpiPropertyDecl, call) : 0;
  vpiHandle formals = decl ? vpi_iterate(vpiPropFormalDecl, decl) : 0;
  vpiHandle formal = formals ? vpi_scan(formals) : 0;
  vpiHandle type = formal ? vpi_handle(vpiTypespec, formal) : 0;
  vpiHandle args = call ? vpi_iterate(vpiArgument, call) : 0;
  vpiHandle event = args ? vpi_scan(args) : 0;
  vpiHandle first = args ? vpi_scan(args) : 0;
  vpiHandle second = args ? vpi_scan(args) : 0;
  vpiHandle pulse = vpi_handle_by_name("top.pulse", 0);
  vpiHandle a = vpi_handle_by_name("top.a", 0);
  printf("named decl=%s", str(vpiName, decl));
  printf(" first_type=%s", str(vpiType, event));
  printf(" event_typespec=%d\n", type && vpi_get(vpiType, type) == vpiEventTypespec);
  int count = !!event + !!first + !!second;
  for (vpiHandle unused; args && (unused = vpi_scan(args));)
    ++count;
  printf("named actual=%d repeated=%d count=%d\n",
         event && pulse && vpi_compare_objects(event, pulse),
         first && second && a && vpi_compare_objects(first, a) &&
             vpi_compare_objects(second, a),
         count);
}
void probe(void) {
  vpiHandle p = vpi_handle_by_name("top.p", 0);
  printf("decl type=%s", str(vpiType, p));
  printf(" name=%s\n", str(vpiName, p));
  if (p) {
    printf("full=%s\n", str(vpiFullName, p));
    vpiHandle f, formals = vpi_iterate(vpiPropFormalDecl, p);
    if (formals)
      while ((f = vpi_scan(formals))) {
        int dir = vpi_get(vpiDirection, f);
        printf("formal %s nodir=%d input=%d typed=%d", str(vpiName, f), dir == vpiNoDirection, dir == vpiInput,
               vpi_handle(vpiTypespec, f) != 0);
        printf(" default=");
        print_expression(vpi_handle(vpiExpr, f));
        putchar('\n');
      }
    vpiHandle variables = vpi_iterate(vpiVariables, p);
    for (vpiHandle local; variables && (local = vpi_scan(variables));) {
      printf("variable %s", str(vpiName, local));
      printf(" type=%s", str(vpiType, local));
      vpiHandle type = vpi_handle(vpiTypespec, local);
      s_vpi_value value = {.format = vpiIntVal};
      value.value.integer = 27;
      vpi_get_value(local, &value);
      int inaccessible = value.format == vpiIntVal &&
                         value.value.integer == 27 &&
                         vpi_chk_error(0) == vpiNotice;
      printf(" typed=%d inaccessible=%d\n",
             type && vpi_get(vpiType, type) == vpiIntTypespec, inaccessible);
    }
    printf("spec=%s\n", str(vpiType, vpi_handle(vpiPropertySpec, p)));
  }
  vpiHandle pa = vpi_handle_by_name("top.pa", 0);
  vpiHandle inst = pa ? vpi_handle(vpiProperty, pa) : 0;
  printf("inst type=%s\n", str(vpiType, inst));
  if (!inst)
    return;
  printf("decl=%s\n", str(vpiName, vpi_handle(vpiPropertyDecl, inst)));
  vpiHandle a, args = vpi_iterate(vpiArgument, inst);
  if (args)
    while ((a = vpi_scan(args))) {
      printf("arg ");
      print_expression(a);
      putchar('\n');
    }
  named_arguments();
}
