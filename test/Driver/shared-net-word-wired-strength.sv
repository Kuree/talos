// RUN: talos -O3 -emit-llvm %s -o %t.ll
// RUN: FileCheck %s --check-prefix=IR < %t.ll
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 6.6.3, 28.11, 28.12: word-wise resolution for wand/triand,
// wor/trior, and mixed-strength drivers with >4 contributions, preserving %v.
module top;
  logic [64:0] d [0:5];
  wand  [64:0] wa;
  wor   [64:0] wo;

  wire  [7:0]  wm;
  logic [7:0]  m0, m1, m2, m3, m4, m5;

  wand  [3:0]  wam;
  logic [3:0]  a0, a1, a2, a3, a4;

  genvar i;
  generate
    for (i = 0; i < 6; i = i + 1) begin : g
      assign wa = d[i];
      assign wo = d[i];
    end
  endgenerate

  assign (weak0,   weak1)   wm = m0;
  assign (pull0,   pull1)   wm = m1;
  assign (strong0, highz1)  wm = m2;
  assign (highz0,  strong1) wm = m3;
  assign (weak0,   strong1) wm = m4;
  assign (supply0, weak1)   wm = m5;

  assign (weak0,   weak1)   wam = a0;
  assign (pull0,   pull1)   wam = a1;
  assign (strong0, strong1) wam = a2;
  assign (strong0, highz1)  wam = a3;
  assign (highz0,  strong1) wam = a4;

  initial begin
    for (int k = 0; k < 6; k = k + 1) d[k] = 65'bz;
    m0 = 8'bz; m1 = 8'bz; m2 = 8'bz; m3 = 8'bz; m4 = 8'bz; m5 = 8'bz;
    a0 = 4'bz; a1 = 4'bz; a2 = 4'bz; a3 = 4'bz; a4 = 4'bz;
    #1;
    $display("z wa=%b wo=%b wm=%b wam=%b", wa[3:0], wo[3:0], wm, wam);

    // Table 6-3 & 6-4: test 0/1/x/z combinations across 6 drivers.
    d[0] = {1'b1, 64'h0000_0000_0000_0000};
    d[1] = {1'b0, 64'hffff_ffff_ffff_ffff};
    d[2] = {1'bx, 64'h0000_0000_0000_000f};
    d[3] = 65'bz;
    d[4] = {1'bz, 64'hzzzz_zzzz_zzzz_z01x};
    d[5] = {1'bz, 64'hzzzz_zzzz_zzzz_zzxz};
    // Clear bit 1 on d[0] to z and bit 2 on d[1] to z to expose 1+x and 0+x.
    d[0][3:0] = 4'bz1z0;
    d[1][3:0] = 4'b1z01;
    d[2][3:0] = 4'bx0x1;
    d[4][3:0] = 4'b1xxz;
    d[5][3:0] = 4'bzzzz;
    #1;
    $display("wired wa=%b,%b wo=%b,%b str=%v,%v",
             wa[3:0], wa[64], wo[3:0], wo[64], wa[0], wo[0]);

    // Mixed strengths:
    // bit 0: weak 0 vs pull 1 -> pull 1 (Pu1)
    // bit 1: strong0/highz1 driving x (L) alone -> x (StL)
    // bit 2: strong0/highz1 driving x (L) + weak 0 -> 0 (630 -> 0)
    // bit 3: weak0/strong1 driving 1 vs pull 0 -> strong 1 (St1)
    // bit 4: supply0/weak1 driving 0 vs strong 1 -> supply 0 (Su0)
    // bit 5: strong0/highz1 driving 0 vs highz0/strong1 driving 1 -> x (StX)
    // bit 6: highz0/strong1 driving x (H) + pull 1 -> 1 (651 -> 1)
    // bit 7: highz0/strong1 driving 0 (releases) + weak 1 -> weak 1 (We1)
    m0 = 8'b1zz0_z0z0;
    m1 = 8'bz1z0_0zz1;
    m2 = 8'bzz0z_zxxz;
    m3 = 8'b0x1z_zzzz;
    m4 = 8'bzzz1_1zzz;
    m5 = 8'bzzz0_zzzz;

    // Mixed-strength wand:
    // bit 0: strong 0 + strong H (x on highz0/strong1) -> 0 (wand!)
    // bit 1: pull 0 + strong H (x on highz0/strong1) -> x (strong beats pull!)
    // bit 2: strong 1 + strong L (x on strong0/highz1) -> x (wand: 0 beats 1, z keeps 1 -> [-6,6])
    // bit 3: strong 0 + pull 1 + weak x -> 0
    a0 = 4'bxzzz;
    a1 = 4'b1z0z;
    a2 = 4'b01z0;
    a3 = 4'bzxzz;
    a4 = 4'bzzxx;
    #1;
    $display("mix wm=%b str=%v,%v,%v,%v,%v,%v,%v,%v wam=%b",
             wm, wm[0], wm[1], wm[2], wm[3], wm[4], wm[5], wm[6], wm[7], wam);
    $finish;
  end
endmodule

// IR-NOT: talos_rt_v1_strength_resolve_kind

// CHECK: z wa=zzzz wo=zzzz wm=zzzzzzzz wam=zzzz
// CHECK-NEXT: wired wa=x000,0 wo=11x1,1 str=St0,St1
// CHECK-NEXT: mix wm=11x010x1 str=Pu1,StL,630,St1,Su0,StX,651,We1 wam=0xx0
