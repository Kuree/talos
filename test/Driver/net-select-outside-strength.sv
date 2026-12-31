// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// A select outside of a net reads x, which %v shows as StX, also where the
// values have two states. No other element's strength shows (IEEE 1800-2023
// 11.5.1, 21.2.1.4). $countdrivers finds no driver there (D.2).
// CHECK: d StX StX StX St1
// CHECK-NEXT: s StX StX StX
// CHECK-NEXT: m StX
// CHECK-NEXT: m We0
// CHECK-NEXT: m StX
// CHECK-NEXT: c 0 0 0 0 0 0
// CHECK-NEXT: c 0 0 0 0 0 0
// CHECK-NEXT: c 0 0 1 0 1 0
// CHECK-NEXT: c 0 0 0 0 0 0
module top;
  wire [2:0] n;
  wire u[1:0];
  assign (weak0, weak1) n = 3'b101;
  assign u[0] = 0, u[1] = 1;
  int i = 3, one = 1;
  longint far = 64'h1_0000_0000;
  bit [99:0] wide = 100'h1 << 70;
  int f, t, a, b, c, m;
  initial begin
    #1 $display("d %v %v %v %v", n[i], n[4], n[far], u[one]);
    $strobe("s %v %v %v", n[wide], u[i], u[2]);
    #1 $monitor("m %v", n[i]);
    #1 i = 1;
    #1 i = -1;
    #1 $monitoroff;
    m = $countdrivers(u[i], f, t, a, b, c);
    $display("c %0d %0d %0d %0d %0d %0d", m, f, t, a, b, c);
    m = $countdrivers(u[wide], f, t, a, b, c);
    $display("c %0d %0d %0d %0d %0d %0d", m, f, t, a, b, c);
    m = $countdrivers(u[one], f, t, a, b, c);
    $display("c %0d %0d %0d %0d %0d %0d", m, f, t, a, b, c);
    m = $countdrivers(u[2], f, t, a, b, c);
    $display("c %0d %0d %0d %0d %0d %0d", m, f, t, a, b, c);
  end
endmodule
