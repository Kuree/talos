// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A null interface selects no net (9.4.2.2, 25.9).
interface bus;
  bit b;
  wire n = b;
endinterface
module top;
  bus a(), b();
  virtual bus v;
  bit y;
  initial #0 forever @* begin
    if (v != null) y = v.n;
    $display("at %0d value %b", $time, y);
  end
  initial begin
    #1 v = a;
    #1 b.b = 1;
    #1 a.b = 1;
    #1 v = b;
    #1 a.b = 0;
    #1 b.b = 0;
    #1 v = null;
    #1 b.b = 1;
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK: at 1 value 0
// CHECK-NEXT: at 3 value 1
// CHECK-NEXT: at 4 value 1
// CHECK-NEXT: at 6 value 0
// CHECK-NEXT: at 7 value 0
// CHECK-NEXT: done
