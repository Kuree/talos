// RUN: talos -O3 --two-state -emit-llvm %s -o %t.ll
// RUN: FileCheck %s --check-prefix=IR < %t.ll
// RUN: talos -O3 --two-state %s -o %t.2s
// RUN: %t.2s | FileCheck %s
// RUN: talos -O0 --two-state %s -o %t.2s0
// RUN: %t.2s0 | FileCheck %s
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 6.6.1, 6.6.3, 6.6.5, 28.12: two-state masked high-Z bank
// pairs enter the word-wise shared resolver directly across >4 drivers.
module top;
  bit [64:0] d [0:5];
  bit [5:0]  en;
  wire [64:0] w;
  tri0 [64:0] t0;
  tri1 [64:0] t1;
  wand [64:0] wa;
  wor  [64:0] wo;

  genvar i;
  generate
    for (i = 0; i < 6; i = i + 1) begin : g
      assign w  = en[i] ? d[i] : 'z;
      assign t0 = en[i] ? d[i] : 'z;
      assign t1 = en[i] ? d[i] : 'z;
      assign wa = en[i] ? d[i] : 'z;
      assign wo = en[i] ? d[i] : 'z;
    end
  endgenerate

  initial begin
    en = 6'b000000;
    for (int k = 0; k < 6; k = k + 1) d[k] = 0;
    #1;
    $display("z w=%h t0=%h t1=%h,%b wa=%h wo=%h str=%v,%v,%v",
             w[15:0], t0[15:0], t1[15:0], t1[64], wa[15:0], wo[15:0],
             w[0], t0[0], t1[0]);

    d[2] = {1'b1, 64'h0123_4567_89ab_cdef};
    en = 6'b000100;
    #1;
    $display("one w=%h,%b t0=%h,%b t1=%h,%b wa=%h,%b wo=%h,%b str=%v,%v",
             w[63:0], w[64], t0[63:0], t0[64], t1[63:0], t1[64],
             wa[63:0], wa[64], wo[63:0], wo[64], w[0], t1[0]);

    // Drive two conflicting values: 0x0f vs 0xf0 on low byte.
    d[5] = {1'b0, 64'h0123_4567_89ab_cdf0};
    en = 6'b100100;
    #1;
    $display("two w=%h,%b t0=%h t1=%h wa=%h wo=%h str=%v,%v,%v",
             w[15:0], w[64], t0[15:0], t1[15:0], wa[15:0], wo[15:0],
             w[0], wa[0], wo[0]);
    $finish;
  end
endmodule

// IR-NOT: talos_rt_v1_strength_resolve_kind
// IR: define internal {{.*}}@__talos_resolve_net_chunk_

// CHECK: z w=0000 t0=0000 t1=ffff,1 wa=0000 wo=0000 str=St0,St0,Pu1
// CHECK-NEXT: one w=0123456789abcdef,1 t0=0123456789abcdef,1 t1=0123456789abcdef,1 wa=0123456789abcdef,1 wo=0123456789abcdef,1 str=StX,St1
// CHECK-NEXT: two w=cdff,1 t0=cdff t1=cdff wa=cde0 wo=cdff str=StX,St0,St1
