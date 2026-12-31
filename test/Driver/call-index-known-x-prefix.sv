// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// An X consumed by case equality leaves a known elaborated index, so
// always_comb uses it for both read and write longest static prefixes
// (IEEE 1800-2023 9.2.2.2.1, 11.4.5, 11.5.3).
module top;
  function automatic int f(int n, string tag);
    $write("%s", tag);
    return n;
  endfunction

  bit [3:0] v, w;
  bit y;
  always_comb v[f(1, "W") + (1'bx === 1'bx)] = v[0];
  always_comb y = w[f(1, "R") + (1'bx === 1'bx)];

  initial begin
    #1 $display(" init %b %b", v[2], y);
    v[0] = 1;
    w[1] = 1;
    #1 $display(" mid %b %b", v[2], y);
    w[2] = 1;
    #1 $display(" end %b %b", v[2], y);
  end
  // CHECK: {{^(WR|RW)}} init 0 0
  // CHECK-NEXT: {{^}}W mid 1 0
  // CHECK-NEXT: {{^}}R end 1 1
endmodule
