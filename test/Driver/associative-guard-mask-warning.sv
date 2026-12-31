// RUN: talos -O3 -emit-sim %s | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t && %t > %t.out 2> %t.err && FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc > %t.out 2> %t.err && FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err

// IEEE 1800-2023 7.8.6, 18.5.12 Figure 18-3: 0 && R is 0 and 1 || R is 1, so
// a state operand that decides a guard excludes reads in the eliminated arm
// without warning or constructing default containers, while 1 && R and 0 || R
// remain random and warn.
//
// SIM: simulation.aggregate.default
// SIM: cf.br ^[[MERGE:bb[0-9]+]](%{{.*}}, %true{{.*}} : !simulation.unpacked_struct<{{.*}}>, i1)
// SIM-NEXT: ^[[MERGE]](%{{.*}}: !simulation.unpacked_struct<{{.*}}>, %[[PRESENT:.*]]: i1):
// SIM-NEXT: cf.cond_br %[[PRESENT]], ^bb{{[0-9]+}}(%{{.*}}), ^[[MISSING:bb[0-9]+]]
// SIM: simulation.assoc.try_read
// SIM-SAME: {simulation.assoc_read_site =
// SIM-NOT: quiet
// SIM: ^[[MISSING]]:
// SIM: simulation.container.create
module top;
  typedef struct { int q[$] = '{1, 2}; } row_t;

  class Excluded;
    int a[int];
    row_t rows[int];
    bit off = 0, on = 1;
    rand bit [3:0] x;
    rand bit y;
    constraint c {
      (off && y) -> x == a[5];
      (y && off) -> x == a[6];
      if (on || y) x == 4; else x == a[7];
      if (y || on) x == 4; else x == a[8];
      !(on || y) -> x == rows[9].q[0];
      y == 1;
    }
  endclass

  class Included;
    int a[int];
    bit off = 0, on = 1;
    rand bit [3:0] x;
    rand bit y;
    constraint c {
      (on && y) -> x == a[10] + 5;
      if (off || y) x == 5; else x == a[11];
      y == 1;
    }
  endclass

  initial begin
    automatic Excluded ex = new;
    automatic Included inc = new;
    // CHECK: ex 1 4 0 0
    $display("ex %0d %0d %0d %0d", ex.randomize(), ex.x, ex.a.num(),
             ex.rows.num());
    // CHECK-NEXT: inc 1 5 0
    // WARN-DAG: warning: {{.*}}associative-guard-mask-warning.sv:44:
    // WARN-DAG: warning: {{.*}}associative-guard-mask-warning.sv:45:
    $display("inc %0d %0d %0d", inc.randomize(), inc.x, inc.a.num());
  end
endmodule
