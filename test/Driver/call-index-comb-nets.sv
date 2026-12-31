// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The longest static prefix of a select of a concatenation uses the elaborated
// index, although the call in the index runs each time (IEEE 1800-2023
// 9.2.2.2.1, 11.5.3). It selects bits of nets and variables.
module top;
  function automatic int shown(int n);
    $write("C");
    return n;
  endfunction
  logic [3:0] v = 0, r = 0;
  wire [3:0] n = r;
  logic y, z;
  int first, second, f0, s0;
  always_comb begin
    y = {v[3:2], n[1:0]}[shown(1)];
    first++;
  end
  always_comb begin
    z = {v, n}[shown(5)];
    second++;
  end
  initial begin
    // The net gets its first value at time 0, which may run a block twice.
    #1 f0 = first;
    s0 = second;
    $display(" start");
    v[3] = 1;
    r[0] = 1;
    #1 $display("other %b %b %0d %0d", y, z, first - f0, second - s0);
    r[1] = 1;
    #1 $display(" net %b %b %0d %0d", y, z, first - f0, second - s0);
    v[1] = 1;
    #1 $display(" variable %b %b %0d %0d", y, z, first - f0, second - s0);
  end
  // CHECK: C start
  // CHECK-NEXT: other 0 0 0 0
  // CHECK-NEXT: {{^}}C net 1 0 1 0
  // CHECK-NEXT: {{^}}C variable 1 1 1 1
endmodule
