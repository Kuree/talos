// RUN: talos -O3 %s -o %t && %t > %t.out 2> %t.err && FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc > %t.out 2> %t.err && FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err

// A constraint that its guard includes reads a missing entry and warns. One
// that the guard excludes does not (IEEE 1800-2023 7.8.6, 18.5.12).
module top;
  typedef struct { int q[$] = '{9, 18}; int v = 6; } row_t;

  class Arms;
    int a[int];
    bit first;
    rand bit [3:0] x, y;
    constraint c {
      if (first) x == a[3];
      else y == a[3];
      first -> y == 1;
      !first -> x == 2;
    }
  endclass

  class Rows;
    row_t a[int];
    bit use_row = 1;
    rand bit [7:0] v;
    constraint c { if (use_row) v == a[11].q[0]; else v == a[12].q[1]; }
  endclass

  class Logic;
    int a[int];
    bit skip;
    rand bit [3:0] x;
    rand bit mode;
    constraint c {
      (skip || a[5] == 0) -> x == 4;
      (skip && a[6] == 0) -> x == 5;
      mode -> x == a[7] + 4;
      mode == 1;
    }
  endclass

  initial begin
    automatic Arms arms = new;
    automatic Rows rows = new;
    automatic Logic both = new;
    // CHECK: arms 1 0 1
    // WARN: warning: {{.*}}associative-guarded-read-warning.sv:14:
    arms.first = 1;
    $display("arms %0d %0d %0d", arms.randomize(), arms.x, arms.y);
    // CHECK-NEXT: arms 1 2 0
    // WARN-NEXT: warning: {{.*}}associative-guarded-read-warning.sv:15:
    arms.first = 0;
    $display("arms %0d %0d %0d", arms.randomize(), arms.x, arms.y);
    // CHECK-NEXT: rows 1 9 0
    // WARN-NEXT: warning: {{.*}}associative-guarded-read-warning.sv:25:
    $display("rows %0d %0d %0d", rows.randomize(), rows.v, rows.a.num());
    // CHECK-NEXT: both 1 4
    // WARN-DAG: warning: {{.*}}associative-guarded-read-warning.sv:34:
    // WARN-DAG: warning: {{.*}}associative-guarded-read-warning.sv:36:
    $display("both %0d %0d", both.randomize(), both.x);
  end
endmodule
