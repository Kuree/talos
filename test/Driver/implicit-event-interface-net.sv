// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Rebinding the virtual variable wakes the process. Net writes do not.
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
// CHECK-NOT: {{.}}
// CHECK: at 1 value 0
// CHECK-NEXT: at 4 value 1
// CHECK-NEXT: at 7 value 1
// CHECK-NEXT: done
