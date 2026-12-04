#include "sv_vpi_user.h"
#include <stdio.h>
static const char *str(PLI_INT32 prop, vpiHandle h) {
  const char *s = h ? vpi_get_str(prop, h) : 0;
  return s ? s : "null";
}
static void report(const char *label, char *name) {
  vpiHandle a = vpi_handle_by_name(name, 0);
  vpiHandle spec = a ? vpi_handle(vpiProperty, a) : 0;
  printf("%s spec=%s", label, str(vpiType, spec));
  if (!spec) {
    printf("\n");
    return;
  }
  printf(" event=%s", str(vpiDecompile, vpi_handle(vpiClockingEvent, spec)));
  printf(" disable=%s", str(vpiDecompile, vpi_handle(vpiDisableCondition, spec)));
  vpiHandle expr = vpi_handle(vpiPropertyExpr, spec);
  printf(" expr=%s\n", str(vpiType, expr));
  if (!expr)
    return;
  int op = vpi_get(vpiOpType, expr);
  printf("overlap_imply=%d nexttime=%d", op == vpiOverlapImplyOp, op == vpiNexttimeOp);
  if (op == vpiNexttimeOp || op == vpiAlwaysOp || op == vpiEventuallyOp)
    printf(" strong=%d", vpi_get(vpiOpStrong, expr));
  printf("\n");
  int n = 0;
  vpiHandle x, it = vpi_iterate(vpiOperand, expr);
  if (it)
    while ((x = vpi_scan(it))) {
      if (vpi_get(vpiType, x) == vpiConstant &&
          vpi_get(vpiConstType, x) != vpiUnboundedConst) {
        s_vpi_value value = {.format = vpiIntVal};
        vpi_get_value(x, &value);
        printf("operand %d\n", value.value.integer);
      } else {
        printf("operand %s\n", str(vpiDecompile, x));
      }
      n++;
    }
  printf("operands=%d\n", n);
}
static int integer(vpiHandle h) {
  s_vpi_value value = {.format = vpiIntVal};
  if (!h)
    return -1;
  vpi_get_value(h, &value);
  return value.value.integer;
}
static void sequence(void) {
  vpiHandle assertion = vpi_handle_by_name("top.ps", 0);
  vpiHandle spec = assertion ? vpi_handle(vpiProperty, assertion) : 0;
  vpiHandle root = spec ? vpi_handle(vpiPropertyExpr, spec) : 0;
  if (!root)
    return;
  vpiHandle outer = vpi_iterate(vpiOperand, root);
  if (!outer)
    return;
  vpiHandle nested = vpi_scan(outer);
  vpiHandle last = vpi_scan(outer);
  vpiHandle outer_delay = vpi_scan(outer);
  vpiHandle inner = nested ? vpi_iterate(vpiOperand, nested) : 0;
  if (!inner)
    return;
  vpiHandle first = vpi_scan(inner);
  vpiHandle second = vpi_scan(inner);
  vpiHandle inner_delay = vpi_scan(inner);
  vpiHandle a = vpi_handle_by_name("top.a", 0);
  vpiHandle b = vpi_handle_by_name("top.b", 0);
  printf("sequence cycle=%d strong=%d nested_cycle=%d inner_delay=%d "
         "outer_delay=%d\n",
         vpi_get(vpiOpType, root) == vpiCycleDelayOp,
         vpi_get(vpiOpStrong, root),
         vpi_get(vpiOpType, nested) == vpiCycleDelayOp, integer(inner_delay),
         integer(outer_delay));
  printf("sequence operands=%d,%d,%d\n",
         first && a && vpi_compare_objects(first, a),
         second && b && vpi_compare_objects(second, b),
         last && a && vpi_compare_objects(last, a));
}
static void case_property(void) {
  vpiHandle assertion = vpi_handle_by_name("top.pc", 0);
  vpiHandle spec = assertion ? vpi_handle(vpiProperty, assertion) : 0;
  vpiHandle root = spec ? vpi_handle(vpiPropertyExpr, spec) : 0;
  if (!root)
    return;
  printf("case kind=%s", str(vpiType, root));
  printf(" condition=%s\n", str(vpiName, vpi_handle(vpiCondition, root)));
  vpiHandle items = vpi_iterate(vpiCasePropertyItem, root);
  if (!items)
    return;
  vpiHandle item;
  while ((item = vpi_scan(items))) {
    printf("case item=%s labels", str(vpiType, item));
    vpiHandle labels = vpi_iterate(vpiExpr, item);
    if (!labels)
      printf("-null");
    else {
      vpiHandle label;
      while ((label = vpi_scan(labels)))
        printf(" %d", integer(label));
    }
    vpiHandle body = vpi_handle(vpiPropertyExpr, item);
    printf(" body=%s\n", str(vpiType, body));
    if (body && vpi_get(vpiType, body) == vpiClockedProp) {
      printf("nested event=%s",
             str(vpiDecompile, vpi_handle(vpiClockingEvent, body)));
      printf(" body=%s\n", str(vpiName, vpi_handle(vpiPropertyExpr, body)));
    }
  }
}
static void sequence_formal(void) {
  vpiHandle declaration = vpi_handle_by_name("top.pseq", 0);
  vpiHandle assertion = vpi_handle_by_name("top.pcall", 0);
  if (!declaration || !assertion)
    return;
  vpiHandle formals = vpi_iterate(vpiPropFormalDecl, declaration);
  vpiHandle instance = vpi_handle(vpiProperty, assertion);
  if (!formals || !instance)
    return;
  vpiHandle formal = vpi_scan(formals);
  vpiHandle value = formal ? vpi_handle(vpiExpr, formal) : 0;
  vpiHandle args = vpi_iterate(vpiArgument, instance);
  vpiHandle actual = args ? vpi_scan(args) : 0;
  printf("sequence formal and actual use property clock=%d,%d\n",
         value && vpi_get(vpiType, value) == vpiClockedProp,
         actual && vpi_get(vpiType, actual) == vpiClockedProp);
}
void probe(void) {
  report("pa", "top.pa");
  report("pn", "top.pn");
  report("pw", "top.pw");
  report("p0", "top.p0");
  report("pe", "top.pe");
  report("pb", "top.pb");
  report("pu", "top.pu");
  report("pv", "top.pv");
  sequence();
  case_property();
  sequence_formal();
}
