// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

// A case statement's semantic children are the selector, every item's labels
// (a pattern case: pattern and optional filter) in item order, then every item
// body followed by the default body. Each vpiCaseItem iterates its own labels
// through vpiExpr and reaches its own body through vpiStmt (IEEE 1800-2023
// 37.72), and an unnamed begin that declares a variable is a scope that owns
// it (37.12, detail 1).
module top;
  int n, total;
  function automatic int f(int k);
    case (k)
      7: begin int t; t = 1; f = t; end
      8: begin int t; t = 2; f = t; end
      default: f = 0;
    endcase
  endfunction
  initial
    case (n)
      4: total = 40;
      5, 6: total = 50;
      default: total = f(n);
    endcase
  typedef union tagged { int A; int B; void C; } u_t;
  u_t u;
  initial
    case (u) matches
      tagged A .x: total = 11;
      tagged B .y &&& (y > 1): total = 21;
      tagged C: total = 31;
      default: total = 41;
    endcase
endmodule

// CHECK: simulation.statement.decl [[FCASE:[0-9]+]] in [[F:[0-9]+]] scope {{[0-9]+}} type 5
// CHECK: simulation.statement.decl [[FITEM0:[0-9]+]] in [[F]] scope {{[0-9]+}} type 6 parent [[FCASE]]
// CHECK-NEXT: simulation.vpi_statement_relation.decl statement [[FCASE]] type 5 selector 6 ordinal 0
// CHECK-NEXT: simulation.statement.decl [[FBLOCK0:[0-9]+]] in [[F]] scope {{[0-9]+}} type 4 parent [[FITEM0]] <{is_scope}>
// CHECK: simulation.statement.decl [[FITEM1:[0-9]+]] in [[F]] scope {{[0-9]+}} type 6 parent [[FCASE]]
// CHECK-NEXT: simulation.vpi_statement_relation.decl statement [[FCASE]] type 5 selector 6 ordinal 1
// CHECK-NEXT: simulation.statement.decl [[FBLOCK1:[0-9]+]] in [[F]] scope {{[0-9]+}} type 4 parent [[FITEM1]] <{is_scope}>

// CHECK: simulation.statement.decl [[CASE:[0-9]+]] in [[P:[0-9]+]] scope {{[0-9]+}} type 5
// CHECK: simulation.statement.decl [[ITEM0:[0-9]+]] in [[P]] scope {{[0-9]+}} type 6 parent [[CASE]]
// CHECK: simulation.statement.decl [[STMT0:[0-9]+]] in [[P]] scope {{[0-9]+}} type 3 parent [[ITEM0]]
// CHECK: simulation.vpi_statement_relation.decl statement [[ITEM0]] type 6 selector 104 ordinal 0 modes 1 to [[STMT0]]
// CHECK: simulation.statement.decl [[ITEM1:[0-9]+]] in [[P]] scope {{[0-9]+}} type 6 parent [[CASE]]
// CHECK: simulation.statement.decl [[STMT1:[0-9]+]] in [[P]] scope {{[0-9]+}} type 3 parent [[ITEM1]]
// CHECK: simulation.vpi_statement_relation.decl statement [[ITEM1]] type 6 selector 104 ordinal 0 modes 1 to [[STMT1]]
// CHECK: simulation.statement.decl [[ITEMD:[0-9]+]] in [[P]] scope {{[0-9]+}} type 6 parent [[CASE]]
// CHECK: simulation.statement.decl [[STMTD:[0-9]+]] in [[P]] scope {{[0-9]+}} type 3 parent [[ITEMD]]

// Each pattern-case item body is reached today through the implicit block
// Slang creates for every pattern item (vpiStmt should name the statement
// itself; see the 37.72 conformance probe).
// CHECK: simulation.statement.decl [[PCASE:[0-9]+]] in [[Q:[0-9]+]] scope {{[0-9]+}} type 5
// CHECK: simulation.statement.decl [[PITEM0:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 6 parent [[PCASE]]
// CHECK: simulation.statement.decl [[PBODY0:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 4 parent [[PITEM0]]
// CHECK: simulation.statement.decl [[PSTMT0:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 3 parent [[PBODY0]]
// CHECK: simulation.statement.decl [[PITEM1:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 6 parent [[PCASE]]
// CHECK: simulation.statement.decl [[PBODY1:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 4 parent [[PITEM1]]
// CHECK: simulation.statement.decl [[PSTMT1:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 3 parent [[PBODY1]]
// CHECK: simulation.statement.decl [[PITEM2:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 6 parent [[PCASE]]
// CHECK: simulation.statement.decl [[PBODY2:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 4 parent [[PITEM2]]
// CHECK: simulation.statement.decl [[PSTMT2:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 3 parent [[PBODY2]]
// CHECK: simulation.statement.decl [[PITEMD:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 6 parent [[PCASE]]
// CHECK: simulation.statement.decl [[PSTMTD:[0-9]+]] in [[Q]] scope {{[0-9]+}} type 3 parent [[PITEMD]]

// CHECK: simulation.vpi_local.decl {{.*}} within [[FBLOCK0]] ordinal 0 hierarchy "top.f.t" debug "t"
// CHECK: simulation.vpi_local.decl {{.*}} within [[FBLOCK1]] ordinal 0 hierarchy "top.f.t{{[^"]*}}" debug "t"

// CHECK-DAG: owned_by <kind = statement, id = [[FITEM0]] : i64> selector 102 iterate ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [7 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[FITEM1]] : i64> selector 102 iterate ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [8 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[ITEM0]] : i64> selector 102 iterate ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [4 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[ITEM1]] : i64> selector 102 iterate ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [5 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[ITEM1]] : i64> selector 102 iterate ordinal 1 : i32 <{immutable_value = #simulation.frozen_constant<value = [6 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[STMT0]] : i64> selector 82 handle ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [40 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[STMT1]] : i64> selector 82 handle ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [50 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[PSTMT0]] : i64> selector 82 handle ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [11 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[PSTMT1]] : i64> selector 82 handle ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [21 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[PSTMT2]] : i64> selector 82 handle ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [31 : i32
// CHECK-DAG: owned_by <kind = statement, id = [[PSTMTD]] : i64> selector 82 handle ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [41 : i32
