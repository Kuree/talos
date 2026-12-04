#include "sv_vpi_user.h"
#include <stdio.h>
static const char *str(PLI_INT32 prop, vpiHandle h) {
  const char *s = h ? vpi_get_str(prop, h) : 0;
  return s ? s : "null";
}
static vpiHandle expr_of(char *assertion) {
  vpiHandle a = vpi_handle_by_name(assertion, 0);
  vpiHandle spec = a ? vpi_handle(vpiProperty, a) : 0;
  return spec ? vpi_handle(vpiPropertyExpr, spec) : 0;
}
static void print_expr(const char *label, vpiHandle x) {
  if (x && vpi_get(vpiType, x) == vpiConstant &&
      vpi_get(vpiConstType, x) != vpiUnboundedConst) {
    s_vpi_value value = {.format = vpiIntVal};
    vpi_get_value(x, &value);
    printf("%s %d\n", label, value.value.integer);
  } else {
    printf("%s %s\n", label, str(vpiDecompile, x));
  }
}
static int operands(const char *label, vpiHandle op) {
  int n = 0;
  vpiHandle x, it = vpi_iterate(vpiOperand, op);
  if (it)
    while ((x = vpi_scan(it))) {
      print_expr(label, x);
      n++;
    }
  return n;
}
static int same(vpiHandle lhs, vpiHandle rhs) {
  return lhs && rhs && vpi_compare_objects(lhs, rhs);
}
static void named_arguments(void) {
  vpiHandle call = expr_of("top.c_named");
  vpiHandle top = vpi_handle_by_name("top", 0);
  vpiHandle pulse = vpi_handle_by_name("top.pulse", 0);
  vpiHandle data = vpi_handle_by_name("top.b", 0);
  vpiHandle measure = vpi_handle_by_name("top.measure", 0);
  vpiHandle decl = call ? vpi_handle(vpiSequenceDecl, call) : 0;
  printf("named kind=%s", str(vpiType, call));
  printf(" decl=%s", str(vpiName, decl));
  printf(" instance=%d\n", call && same(vpi_handle(vpiInstance, call), top));
  vpiHandle args = call ? vpi_iterate(vpiArgument, call) : 0;
  if (!args)
    return;
  vpiHandle x = vpi_scan(args);
  vpiHandle y = vpi_scan(args);
  vpiHandle actual = vpi_scan(args);
  vpiHandle amount = vpi_scan(args);
  printf("named args=%d,%d,%d,%d end=%d\n", same(x, pulse), same(y, pulse),
         same(actual, data), same(amount, measure), vpi_scan(args) == 0);
}
static void grouped_event_argument(void) {
  vpiHandle call = expr_of("top.c_group");
  vpiHandle pulse = vpi_handle_by_name("top.pulse", 0);
  vpiHandle other = vpi_handle_by_name("top.other", 0);
  vpiHandle args = call ? vpi_iterate(vpiArgument, call) : 0;
  vpiHandle group = args ? vpi_scan(args) : 0;
  vpiHandle members = group ? vpi_iterate(vpiOperand, group) : 0;
  if (!members)
    return;
  vpiHandle first = vpi_scan(members);
  vpiHandle second = vpi_scan(members);
  printf("grouped event_or=%d members=%d,%d end=%d\n",
         vpi_get(vpiOpType, group) == vpiEventOrOp, same(first, pulse),
         same(second, other), vpi_scan(members) == 0);
}
static void unbounded_argument(void) {
  vpiHandle call = expr_of("top.c_range");
  vpiHandle decl = call ? vpi_handle(vpiSequenceDecl, call) : 0;
  vpiHandle formals = decl ? vpi_iterate(vpiSeqFormalDecl, decl) : 0;
  vpiHandle formal = formals ? vpi_scan(formals) : 0;
  vpiHandle args = call ? vpi_iterate(vpiArgument, call) : 0;
  printf("unbounded decl=%s", str(vpiName, decl));
  printf(" default=%s",
         str(vpiDecompile, formal ? vpi_handle(vpiExpr, formal) : 0));
  printf(" actual=%s", str(vpiDecompile, args ? vpi_scan(args) : 0));
  printf(" end=%d\n", args && vpi_scan(args) == 0);
}
static void match_assignments(char *name, int operator, char *subject_name) {
  vpiHandle declaration = vpi_handle_by_name(name, 0);
  vpiHandle signal = vpi_handle_by_name(subject_name, 0);
  vpiHandle sequence = declaration ? vpi_handle(vpiExpr, declaration) : 0;
  vpiHandle variables =
      declaration ? vpi_iterate(vpiVariables, declaration) : 0;
  vpiHandle local = variables ? vpi_scan(variables) : 0;
  vpiHandle subject = sequence;
  int exact = sequence != 0;
  if (operator && sequence) {
    exact = vpi_get(vpiOpType, sequence) == operator &&
            !vpi_iterate(vpiMatchItem, sequence);
    vpiHandle args = vpi_iterate(vpiOperand, sequence);
    subject = args ? vpi_scan(args) : 0;
  }
  printf("%s subject=%d operation=%d\n", name, same(subject, signal), exact);
  vpiHandle items = subject ? vpi_iterate(vpiMatchItem, subject) : 0;
  int count = 0;
  for (vpiHandle item; items && (item = vpi_scan(items)); ++count) {
    printf("item type=%s", str(vpiType, item));
    printf(" op=%s", str(vpiOpType, item));
    printf(" blocking=%d local=%d", vpi_get(vpiBlocking, item),
           same(vpi_handle(vpiLhs, item), local));
    vpiHandle rhs = vpi_handle(vpiRhs, item);
    if (rhs && vpi_get(vpiType, rhs) == vpiConstant) {
      s_vpi_value value = {.format = vpiIntVal};
      vpi_get_value(rhs, &value);
      printf(" rhs=%d\n", value.value.integer);
    } else
      printf(" rhs=%s\n", str(vpiDecompile, rhs));
  }
  printf("match count=%d\n", count);
}
static void match_calls(void) {
  vpiHandle subject = expr_of("top.c_actions");
  printf("compiled match subject=%d\n",
         same(subject, vpi_handle_by_name("top.a", 0)));
  vpiHandle items = subject ? vpi_iterate(vpiMatchItem, subject) : 0;
  for (vpiHandle item; items && (item = vpi_scan(items));) {
    int type = vpi_get(vpiType, item);
    printf("subroutine match %s", str(vpiType, item));
    printf(" name=%s", str(vpiName, item));
    if (type == vpiTaskCall || type == vpiFuncCall) {
      vpiHandle expected = vpi_handle_by_name(
          type == vpiTaskCall ? "top.record_task" : "top.record_function", 0);
      vpiHandle target =
          vpi_handle(type == vpiTaskCall ? vpiTask : vpiFunction, item);
      vpiHandle args = vpi_iterate(vpiArgument, item);
      vpiHandle arg = args ? vpi_scan(args) : 0;
      s_vpi_value value = {.format = vpiIntVal};
      if (arg)
        vpi_get_value(arg, &value);
      printf(" target=%d arg=%d end=%d", same(target, expected),
             value.value.integer, args && vpi_scan(args) == 0);
    }
    puts("");
  }
  printf("subroutine match end=%d\n", items != 0);
}
void probe(void) {
  vpiHandle e = expr_of("top.c_int");
  printf("top=%s intersect=%d\n", str(vpiType, e), e && vpi_get(vpiOpType, e) == vpiIntersectOp);
  printf("top decompile=%s\n", str(vpiDecompile, e));
  printf("calls decompile=%s\n", str(vpiDecompile, expr_of("top.c_calls")));
  printf("package decompile=%s\n", str(vpiDecompile, expr_of("top.c_package")));
  printf("escaped decompile=%s\n", str(vpiDecompile, expr_of("top.c_escaped")));
  printf("colon package decompile=%s\n",
         str(vpiDecompile, expr_of("top.c_colon_package")));
  vpiHandle matched = vpi_handle_by_name("top.matched_decl", 0);
  printf("match decompile=%s\n",
         str(vpiDecompile, matched ? vpi_handle(vpiExpr, matched) : 0));
  vpiHandle it = e ? vpi_iterate(vpiOperand, e) : 0;
  vpiHandle inst = it ? vpi_scan(it) : 0, delay = it ? vpi_scan(it) : 0;
  printf("operand0=%s", str(vpiType, inst));
  printf(" decl=%s\n", str(vpiName, inst ? vpi_handle(vpiSequenceDecl, inst) : 0));
  vpiHandle x, args = inst ? vpi_iterate(vpiArgument, inst) : 0;
  if (args)
    while ((x = vpi_scan(args)))
      print_expr("arg", x);
  printf("operand1=%s cycle_delay=%d\n", str(vpiType, delay), delay && vpi_get(vpiOpType, delay) == vpiCycleDelayOp);
  if (delay)
    printf("delay operands=%d\n", operands("delay", delay));
  vpiHandle r = expr_of("top.c_rep");
  printf("repeat=%s consecutive=%d\n", str(vpiType, r), r && vpi_get(vpiOpType, r) == vpiConsecutiveRepeatOp);
  if (r)
    printf("repeat operands=%d\n", operands("operand", r));
  named_arguments();
  grouped_event_argument();
  unbounded_argument();
  vpiHandle strong = expr_of("top.p_strong");
  vpiHandle weak = expr_of("top.p_weak");
  if (strong && weak)
    printf("strength kinds=%d,%d strong=%d weak=%d\n",
           vpi_get(vpiType, strong) == vpiSequenceInst,
           vpi_get(vpiType, weak) == vpiSequenceInst,
           vpi_get(vpiOpStrong, strong), vpi_get(vpiOpStrong, weak));
  match_assignments("top.matched_decl", 0, "top.a");
  match_assignments("top.first_items", vpiFirstMatchOp, "top.a");
  match_assignments("top.repeat_items", vpiConsecutiveRepeatOp, "top.a");
  match_assignments("top.parameter_items", 0, "top.sample_enable");
  match_calls();
}
