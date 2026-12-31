// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.ts && %t.ts | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// Packed concatenations and replications cast to string form their packed
// value first; uncertain keys fall back to the whole array (6.16, 11.4.12).
module top;
  int q[string] = '{default: 0};
  logic [129:0] w[string] = '{default: 130'd0};
  bit [3:0] nib = 4'h1;
  int a, u, b12, ab, sab, rep, dyn, xk;
  logic [129:0] wide_out;

  // NAMES: always_comb {top.q["A"]}
  always_comb a = q[string'({4'h4, 4'h1})];
  // NAMES-NEXT: always_comb {top.q["U"]}
  always_comb u = q[string'({4{2'b01}})];
  // NAMES-NEXT: always_comb {top.q["B"]}
  always_comb b12 = q[string'({8'h00, 4'h4, 4'h2})];
  // NAMES-NEXT: always_comb {top.q["AB"]}
  always_comb ab = q[{"A", "B"}];
  // NAMES-NEXT: always_comb {top.q["AB"]}
  always_comb sab = q[{string'("A"), string'({4'h4, 4'h2})}];
  // NAMES-NEXT: always_comb {top.q["XX"]}
  always_comb rep = q[{2{string'("X")}}];
  // NAMES-NEXT: always_comb {top.w["A"]}
  always_comb wide_out = w[string'({4'h4, 4'h1})];
  // NAMES-NEXT: always_comb {top.nib, top.q}
  always_comb dyn = q[string'({4'h4, nib})];
  // NAMES-NEXT: always_comb {top.q}
  always_comb xk = q[string'({4'h4, 4'b000x})];

  initial begin
    #1 q["A"] = 1; q["U"] = 2; q["B"] = 3; q["AB"] = 4; q["XX"] = 5;
    q["@"] = 6;
    w["A"] = 130'd1 << 129;
    #1 $display("r1 %0d %0d %0d %0d %0d %0d %0d %0d %b",
                a, u, b12, ab, sab, rep, dyn, xk, wide_out[129]);
    #1 nib = 4'h2; q["B"] = 9; q["U"] = 8;
    #1 $display("r2 %0d %0d %0d %0d", a, u, b12, dyn);
    $finish(0);
  end
endmodule

// CHECK: r1 1 2 3 4 4 5 1 6 1
// CHECK-NEXT: r2 1 8 9 9
