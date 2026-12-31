// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos --std=1800-2023 -O0 -emit-sim %s -o - | FileCheck %s --check-prefix=IR

// IEEE 1800-2023 9.2.2.2.1, 9.4.2.2, 11.4.5, 16.5.1:
// - Unpacked array ==, !=, ===, !== outside sampled assertions keep normal
//   sensitivity (always_comb, assign, always_latch, always @*). A loop
//   comparing values must still watch the arrays it reads.
// - Slices and localparam unpacked arrays compare legally both procedurally
//   and in concurrent assertions.
module top;
  bit clk;
  always #5 clk = !clk;

  typedef struct {
    int v[12];
    int w;
  } S;
  S sa, sb;
  int na[3][12], nb[3][12];
  int sl_a[20], sl_b[30];
  localparam int P[12] = '{default: 3};
  int p_var[12] = '{default: 3};

  bit en = 1;
  bit y_comb, y_latch, y_nest, y_star;
  wire y_assign = (sa.v == sb.v);

  always_comb y_comb = (sa.v == sb.v);
  always_latch if (en) y_latch = (sa.v === sb.v);
  always_comb y_nest = (na[1] == nb[1]);
  always @* y_star = (sa.v == sb.v);

  int sl_pass, sl_fail, par_pass, par_fail;
  assert property (@(posedge clk) sl_a[0:9] == sl_b[5:14]) sl_pass++; else sl_fail++;
  assert property (@(posedge clk) P == p_var) par_pass++; else par_fail++;

  initial begin
    #2;
    $display("t0 comb=%0d assign=%0d latch=%0d nest=%0d star=%0d sl=%0d%0d par=%0d%0d%0d",
             y_comb, y_assign, y_latch, y_nest, y_star,
             sl_a[0:9] == sl_b[5:14], sl_a[0:9] != sl_b[5:14],
             P == p_var, P != p_var, P === p_var);
    #4; // after posedge clk at #5
    sa.v[11] = 1;
    na[1][4] = 1;
    sl_a[9] = 1;
    p_var[11] = 1;
    #2;
    $display("t1 comb=%0d assign=%0d latch=%0d nest=%0d star=%0d sl=%0d%0d par=%0d%0d%0d",
             y_comb, y_assign, y_latch, y_nest, y_star,
             sl_a[0:9] == sl_b[5:14], sl_a[0:9] != sl_b[5:14],
             P == p_var, P != p_var, P === p_var);
    sb.v[11] = 1;
    #2;
    $display("t2 comb=%0d assign=%0d latch=%0d nest=%0d star=%0d",
             y_comb, y_assign, y_latch, y_nest, y_star);
    #18; // after posedge clk at #15 and #25
    $display("assert sl=%0d/%0d par=%0d/%0d", sl_pass, sl_fail, par_pass, par_fail);
    $finish(0);
  end
endmodule

// CHECK: t0 comb=1 assign=1 latch=1 nest=1 star=0 sl=10 par=101
// CHECK: t1 comb=0 assign=0 latch=0 nest=0 star=0 sl=01 par=010
// CHECK: t2 comb=1 assign=1 latch=1 nest=0 star=1
// CHECK: assert sl=1/2 par=1/2

// The continuous assignment watches the two complete v members.
// IR-LABEL: simulation.func private @unit_3(
// IR-NOT: simulation.ref.array_element
// IR: %[[LEFT:.*]] = simulation.ref.subelement %arg1{{\[\[0\]\]}}
// IR: %[[RIGHT:.*]] = simulation.ref.subelement %arg2{{\[\[0\]\]}}
// IR: simulation.suspend.any %[[LEFT]], %[[RIGHT]] edges [0, 0]
