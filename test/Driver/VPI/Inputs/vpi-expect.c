#include "sv_vpi_user.h"
#include <stdio.h>

static int is_kind(vpiHandle object, int kind) {
  return object && vpi_get(vpiType, object) == kind;
}

static int same(vpiHandle left, vpiHandle right) {
  return left && right && vpi_compare_objects(left, right);
}

static int writes(vpiHandle action, const char *name) {
  return is_kind(action, vpiAssignment) &&
         same(vpi_handle(vpiLhs, action),
              vpi_handle_by_name((PLI_BYTE8 *)name, NULL));
}

void inspect_expect(int first_line) {
  vpiHandle scope = vpi_handle_by_name("top.scenario", NULL);
  vpiHandle specs[2] = {NULL, NULL};
  int expects = 0, named = 0, clocked = 0, negate = 0;
  int passes = 0, elses = 0, exact_scope = 0, ranges = 0;

  vpiHandle statements = scope ? vpi_iterate(vpiStmt, scope) : NULL;
  for (vpiHandle stmt; statements && (stmt = vpi_scan(statements));) {
    if (!is_kind(stmt, vpiExpectStmt))
      continue;
    ++expects;
    int first = vpi_get(vpiLineNo, stmt) == first_line;
    vpiHandle pass = vpi_handle(vpiStmt, stmt);
    vpiHandle fail = vpi_handle(vpiElseStmt, stmt);
    passes += first && writes(pass, "top.passed");
    elses += first ? writes(fail, "top.wrong")
                   : !pass && writes(fail, "top.failed");
    exact_scope += same(vpi_handle(vpiScope, stmt), scope);
    ranges += vpi_get(vpiColumn, stmt) == 5 &&
              (first ? (vpi_get(vpiStartLine, stmt) == first_line &&
                        vpi_get(vpiEndLine, stmt) == first_line + 3 &&
                        vpi_get(vpiEndColumn, stmt) == 17)
                     : (vpi_get(vpiStartLine, stmt) == first_line + 4 &&
                        vpi_get(vpiEndLine, stmt) == first_line + 4 &&
                        vpi_get(vpiEndColumn, stmt) == 52));

    vpiHandle spec = vpi_handle(vpiPropertySpec, stmt);
    if (!is_kind(spec, vpiPropertySpec))
      continue;
    specs[first ? 0 : 1] = spec;
    vpiHandle expr = vpi_handle(vpiPropertyExpr, spec);
    if (first) {
      vpiHandle expected = vpi_handle_by_name("top.succeeds", NULL);
      vpiHandle definition = expected ? vpi_handle(vpiPropertySpec, expected)
                                      : NULL;
      vpiHandle clock = definition ? vpi_handle(vpiClockingEvent, definition)
                                   : NULL;
      named += is_kind(expr, vpiPropertyInst) &&
               same(vpi_handle(vpiPropertyDecl, expr), expected) &&
               is_kind(definition, vpiPropertySpec) && !same(spec, definition) &&
               is_kind(clock, vpiOperation) &&
               vpi_get(vpiOpType, clock) == vpiPosedgeOp &&
               !vpi_handle(vpiClockingEvent, spec);
    } else {
      vpiHandle clock = vpi_handle(vpiClockingEvent, spec);
      clocked += is_kind(clock, vpiOperation) &&
                 vpi_get(vpiOpType, clock) == vpiPosedgeOp;
      negate += is_kind(expr, vpiOperation) &&
                vpi_get(vpiOpType, expr) == vpiNotOp;
    }
  }

  int distinct = specs[0] && specs[1] && !same(specs[0], specs[1]);
  printf("expect=%d specs=%d distinct=%d named=%d clocked=%d negate=%d\n",
         expects, !!specs[0] + !!specs[1], distinct, named, clocked, negate);
  printf("pass=%d else=%d scope=%d ranges=%d\n", passes, elses, exact_scope,
         ranges);
}

// CHECK: expect=2 specs=2 distinct=1 named=1 clocked=1 negate=1
// CHECK-NEXT: pass=1 else=2 scope=2 ranges=2
// CHECK-NEXT: outcomes=1,0,3
