// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=PLAN

// The written entries do not copy or allocate either map; the whole map stays
// watched with own writes suppressed (9.2.2.2.1, 11.5.3). The index remains an
// input.
module top;
  int m[int], i, n, y, z;
  typedef struct { int m[string]; int other; } S;
  S s;
  string k;
  always_comb begin
    if (0) begin
      y=m[i];
      m[3]=4;
      z=s.m[k];
      s.m["a"]=5;
    end
    n++;
  end
  initial begin
    #1 i=4; #1 k="b";
    #1 $display("%0d %0d %0d",n,m.size(),s.m.size());
    $finish(0);
  end
endmodule
// PLAN: always_comb {top.i, top.k, top.m, top.s<0+64>}
// CHECK: 3 0 0
