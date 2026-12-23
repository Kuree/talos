// A module has a vpiPort for each port, whether or not its type is packed
// (IEEE 1800-2023 37.14). Such a port is no vector, so $dumpports has no
// variable for it, as with --vpi=off.

// RUN: %target_clang %target_pic -c %S/Inputs/unpacked-ports.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe +dump=%t.evcd | FileCheck %s
// RUN: FileCheck --check-prefix=EVCD %s --input-file=%t.evcd

typedef struct { int x; logic y; } record;

module whole(input real r, input string s, input int a[2],
             output logic [3:0] u[2], input record st, input int q[$],
             input logic [3:0] v, inout wire [1:0] w[2]);
  assign u[0] = v;
  assign u[1] = 4'(a[1]) + 4'(st.x) + 4'(q.size());
endmodule

module part(input logic [3:0] row[2], ref int one[2], output record so);
  assign so = '{one[1], row[0][0]};
endmodule

module top;
  real r = 1.5;
  string s = "ab";
  int a[2] = '{3, 4}, grid[3][2] = '{'{1, 2}, '{3, 4}, '{5, 6}}, q[$] = '{1};
  logic [3:0] u[2], table_[2][2] = '{'{1, 2}, '{3, 4}}, v = 9;
  record st = '{2, 1}, out[2];
  wire [1:0] w[2];
  whole whole(r, s, a, u, st, q, v, w);
  part part(table_[1], grid[2], out[1]);
  import "DPI-C" context function void ports();
  string file;
  initial begin
    if ($value$plusargs("dump=%s", file)) $dumpports(top.whole, file);
    #1 ports();
    $display("%0d %0d %0d %b", u[0], u[1], out[1].x, out[1].y);
    $finish(0);
  end
endmodule

// CHECK-DAG: top.whole 0 r dir 1 low vpiRealNet high vpiRealVar
// CHECK-DAG: top.whole 1 s dir 1 low vpi{{.*}} high vpiStringVar
// CHECK-DAG: top.whole 2 a dir 1 low vpiNetArray high vpiRegArray
// CHECK-DAG: top.whole 3 u dir 2 low vpiRegArray high vpiRegArray
// CHECK-DAG: top.whole 4 st dir 1 low vpiStructNet high vpiStructVar
// CHECK-DAG: top.whole 5 q dir 1 low vpi{{.*}} high vpiRegArray
// CHECK-DAG: top.whole 6 v dir 1 low vpiNet high vpiReg
// CHECK-DAG: top.whole 7 w dir 3 low vpiNetArray high vpiNetArray
// CHECK-DAG: top.part 0 row dir 1 low vpiNetArray
// CHECK-DAG: top.part 1 one dir {{[0-9]}} low vpiRefObj
// CHECK-DAG: top.part 2 so dir 2 low vpiStructVar
// CHECK: row[0] = 3
// CHECK-NEXT: 9 7 6 1

// EVCD: $var port
// EVCD-SAME: v $end
// EVCD-NOT: $var
