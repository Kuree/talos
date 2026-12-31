// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3: $monitor displays when the value of an argument
// changes, also when the text of the display stays the same. The simulation
// time alone causes no display. A new display list leaves the monitor flag as
// it is: while the flag is off, the list waits for $monitoron.
module top;
  string s = "xy", t = "z";
  int v;
  initial begin
    $monitor("%s%s", s, t);
    #1 s = "x";
    t = "yz";
    #1 s = "xy";
    t = "zz";
    #1 $monitoroff;
    $monitor("v=%0d at %0t", v, $time);
    #1 v = 1;
    #1 $monitoron;
    #1 v = 2;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}xyz
// CHECK-NEXT: {{^}}xyz
// CHECK-NEXT: {{^}}xyzz
// CHECK-NEXT: v=1 at 5
// CHECK-NEXT: v=2 at 6
// CHECK-NOT: v=
