// RUN: %target_plugin_cxx %target_pic -c %S/Inputs/vpi-gate-delays-put-failure.cpp -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O1 %s %t.probe.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): vpi_put_delays gives delays to
// the gate g, which has none of its own. An append (lrm-2023.txt:73356) that
// fails because memory runs out reports an error (38.2,
// lrm-2023.txt:71060) and changes nothing: vpi_get_delays still reads the
// delays the first put gave, the gate still drives with them, and the next
// append adds its delta once. The bytecode twin
// (vpi-gate-delays-put-failure-bytecode.test) expects the same lines.
// CHECK: 0 0
// CHECK-NEXT: put error=0
// CHECK-NEXT: failed append error=1
// CHECK-NEXT: after failure rise=3 fall=3 turnoff=3
// CHECK-NEXT: append error=0
// CHECK-NEXT: after append rise=5 fall=5 turnoff=5
// CHECK-NEXT: 15 1
// CHECK-NEXT: 25 0
// CHECK-NOT: {{.}}

`timescale 1ns / 1ns
module top;
  reg a = 0;
  wire y;
  buf g(y, a);
  import "DPI-C" context function void put_with_failure();
  initial $monitor("%0t %b", $time, y);
  initial begin
    #1 put_with_failure();
    #9 a = 1;
    #10 a = 0;
    #10 $finish;
  end
endmodule
