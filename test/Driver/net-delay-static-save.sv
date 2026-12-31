// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.read && %t.read | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// A function in a net delay writes its real static return variable and static
// local variable, so the next evaluation, another caller, and waiting
// processes see the saved values (IEEE 1800-2023 13.4.1, 13.4.2, 28.16).
// CHECK: y5=1 z5=1 obs=3
// CHECK-NEXT: y7=1 z7=1
// CHECK-NEXT: y10=0 z10=0 ret=3 local=3

`timescale 1ns/1ns
module top;
  int n = 3, obs;
  bit src;
  function int latency(input int x);
    if (x > 0) latency = x;
    else latency = latency;
  endfunction
  function automatic int local_delay(input int x);
    static int saved;
    if (x > 0) saved = x;
    return saved;
  endfunction
  wire #(latency(n)) y;
  wire #(local_delay(n)) z;
  assign y = src;
  assign z = src;
  always @(local_delay.saved) obs = local_delay.saved;
  initial begin
    #1 src = 1;
    #4 $display("y5=%b z5=%b obs=%0d", y, z, obs);
    n = 0;
    #1 src = 0;
    #1 $display("y7=%b z7=%b", y, z);
    #3 $display("y10=%b z10=%b ret=%0d local=%0d", y, z, latency(0),
                local_delay(0));
  end
endmodule
