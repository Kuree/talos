// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// In @*, invalid constant selections still name their whole variable, while
// always_comb reads nothing (IEEE 1800-2023 7.4.5, 7.10.1, 9.2.2.2.1, 9.4.2.2).
// A @* block waits for the whole union as soon as any read is ordinary, and
// keeps the converted comparison only when all reads of the union convert
// (7.3.1, 9.4.2.2).
module top;
  bit [3:0] v;
  logic [129:0] w;
  int q[$] = '{0, 0};
  int a, b, c, d, e, y;
  union packed { bit [129:0] c; logic [129:0] r; } u_mix, u_conv;
  int mix_runs, conv_runs;
  bit sink_mix, sink_conv;

  always @* begin if (v[7:6]) ; a++; end
  always @* begin if (q[-1]) ; b++; end
  always @* begin if (w[140:135]) ; c++; end
  always @* y = q[-1] + 1;
  always_comb begin if (v[7:6] || q[-1]) ; d++; end
  always_comb begin if (w[140:135]) ; e++; end

  always @* begin sink_mix = u_mix.c[7] ^ u_mix.r[4]; mix_runs++; end
  always @* begin sink_conv = u_conv.c[7]; conv_runs++; end

  initial begin
    #1 v[0] = 1;
    #1 q[0] = 9;
    #1 w[0] = 1'b1;
    #1 $display("inv %0d %0d %0d %0d %0d %0d", a, b, c, y, d, e);

    u_mix.r[7] = 1'b1; #1;
    u_mix.r[129] = 1'b1; #1;
    u_mix.r[4] = 1'b1; #1;
    $display("mix %0d", mix_runs);

    u_conv.r[7] = 1'bz; #1;
    u_conv.r[7] = 1'b0; #1;
    u_conv.r[129] = 1'b1; #1;
    u_conv.r[7] = 1'b1; #1;
    $display("conv %0d", conv_runs);
    $finish(0);
  end
endmodule
// CHECK: inv 1 1 1 1 1 1
// CHECK-NEXT: mix 3
// CHECK-NEXT: conv 1
// TWO: inv 1 1 1 1 1 1
// TWO-NEXT: mix 3
// TWO-NEXT: conv 2
