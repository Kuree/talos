#include "sv_vpi_user.h"
#include <stdio.h>
static const char *str(PLI_INT32 prop, vpiHandle h) {
  const char *s = h ? vpi_get_str(prop, h) : 0;
  return s ? s : "null";
}
static int integer_value(vpiHandle constant) {
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(constant, &value);
  return value.value.integer;
}
static void print_sequence(vpiHandle sequence) {
  if (sequence && vpi_get(vpiType, sequence) == vpiSequenceInst) {
    printf("call %s\n", str(vpiName, vpi_handle(vpiSequenceDecl, sequence)));
    return;
  }
  int op = sequence && vpi_get(vpiType, sequence) == vpiOperation
               ? vpi_get(vpiOpType, sequence)
               : 0;
  if (op == vpiFirstMatchOp || op == vpiIntersectOp) {
    puts(op == vpiFirstMatchOp ? "first_match" : "intersect");
    return;
  }
  if (op != vpiCycleDelayOp) {
    printf("%s\n", str(vpiDecompile, sequence));
    return;
  }
  vpiHandle operands = vpi_iterate(vpiOperand, sequence);
  if (!operands) {
    puts("missing delay operands");
    return;
  }
  vpiHandle lhs = vpi_scan(operands), rhs = vpi_scan(operands);
  vpiHandle minimum = vpi_scan(operands), maximum = vpi_scan(operands);
  if (!minimum) {
    puts("missing local delay");
    return;
  }
  printf("%s", str(vpiDecompile, lhs));
  if (maximum)
    printf(" ##[%d:%d] ", integer_value(minimum), integer_value(maximum));
  else
    printf(" ##%d ", integer_value(minimum));
  printf("%s\n", str(vpiDecompile, rhs));
}
static void report(char *name, int declaration) {
  vpiHandle a = vpi_handle_by_name(name, 0);
  vpiHandle spec = a && !declaration ? vpi_handle(vpiProperty, a) : 0;
  vpiHandle expr = declaration && a ? vpi_handle(vpiExpr, a)
                   : spec           ? vpi_handle(vpiPropertyExpr, spec)
                                    : 0;
  printf("%s expr=%s\n", name, str(vpiType, expr));
  int n = 0;
  vpiHandle c, it = expr ? vpi_iterate(vpiClockedSeq, expr) : 0;
  if (it)
    while ((c = vpi_scan(it))) {
      printf("clocked=%s", str(vpiType, c));
      printf(" event=%s", str(vpiDecompile, vpi_handle(vpiClockingEvent, c)));
      printf(" seq=");
      print_sequence(vpi_handle(vpiExpr, c));
      n++;
    }
  printf("clocked count=%d\n", n);
}
void probe(void) {
  report("top.ma", 0);
  report("top.merge", 0);
  report("top.paren", 0);
  report("top.inherited", 0);
  report("top.same", 0);
  report("top.declared", 1);
  report("top.named_call", 0);
  report("top.match_decl", 1);
  report("top.intersect_decl", 1);
}
