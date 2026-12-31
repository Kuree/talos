// RUN: talos -O3 -emit-llvm %s -o %t.ll
// RUN: FileCheck %s --check-prefix=IR < %t.ll
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 6.6.1, 6.6.5, 28.10, 28.12: word-wise resolution for more
// than four strong drivers on wire, tri0, tri1, and pullup/pulldown nets,
// preserving exact %v strengths and overlapping partial drivers.
module top;
  logic [64:0] d [0:5];
  wire  [64:0] w;
  tri0  [64:0] t0;
  tri1  [64:0] t1;
  wire  [7:0]  wp;
  logic [7:0]  pdrv [0:4];

  genvar i;
  generate
    for (i = 0; i < 6; i = i + 1) begin : g
      assign w  = d[i];
      assign t0 = d[i];
      assign t1 = d[i];
    end
    for (i = 0; i < 5; i = i + 1) begin : gp
      assign wp = pdrv[i];
    end
  endgenerate

  pullup   pu [3:0] (wp[3:0]);
  pulldown pd [3:0] (wp[7:4]);

  // Overlapping part driver across bits [64:60] of w.
  logic [4:0] part;
  assign w[64:60] = part;

  initial begin
    for (int k = 0; k < 6; k = k + 1) d[k] = 65'bz;
    for (int k = 0; k < 5; k = k + 1) pdrv[k] = 8'bz;
    part = 5'bz;
    #1;
    $display("allz w=%b t0=%b t1=%b wp=%b str=%v,%v,%v,%v,%v",
             w[3:0], t0[3:0], t1[3:0], wp, w[0], t0[0], t1[0], wp[0], wp[7]);

    d[2] = {1'b1, 64'h0123_4567_89ab_cdef};
    pdrv[3] = 8'b10zz_zz01;
    #1;
    $display("one w=%h,%b t0=%h,%b t1=%h,%b wp=%b str=%v,%v,%v,%v",
             w[63:0], w[64], t0[63:0], t0[64], t1[63:0], t1[64], wp,
             w[0], t0[0], wp[0], wp[2]);

    // Conflict on low nibble + x on driver 4 + overlapping part drive on [64:60].
    d[5] = {1'b0, 64'h0123_4567_89ab_cde0};
    d[4] = {1'bz, 64'hzzzz_zzzz_zzzz_zzxz};
    part = 5'b10101;
    #1;
    $display("mix w=%h,%b t0=%b t1=%b str=%v,%v,%v",
             w[63:0], w[64], t0[7:0], t1[7:0], w[0], w[64], t1[0]);
    $finish;
  end
endmodule

// IR-NOT: talos_rt_v1_strength_resolve_kind

// CHECK: allz w=zzzz t0=0000 t1=1111 wp=00001111 str=HiZ,Pu0,Pu1,Pu1,Pu0
// CHECK-NEXT: one w=0123456789abcdef,1 t0=0123456789abcdef,1 t1=0123456789abcdef,1 wp=10001101 str=St1,St1,St1,Pu1
// CHECK-NEXT: mix w=X123456789abcdxx,x t0=xxxxxxxx t1=xxxxxxxx str=StX,StX,StX
