// RUN: %talos -O0 --execution-tier=bytecode %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode --vpi=read %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode --debug-check-wakeups %s -o %t.wk && %t.wk | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode --two-state %s -o %t.2s && %t.2s | FileCheck %s --check-prefix=TWOSTATE

module rev_alias(inout wire [0:64] port_net);
  assign port_net = 65'h0_0000_0000_0000_0000;
endmodule

module top;
  // 16-driver 65-bit wire.
  logic [64:0] d [0:15];
  logic [15:0] en;
  wire [64:0] bus;
  genvar gi;
  generate
    for (gi = 0; gi < 16; gi = gi + 1) begin : g_bus
      assign bus = en[gi] ? d[gi] : 65'bz;
    end
  endgenerate

  // 6-driver 65-bit wand, wor, tri0, tri1, supply0, supply1.
  logic [64:0] wd [0:5];
  logic [5:0] wen;
  wand [64:0] w_and;
  wor [64:0] w_or;
  tri0 [64:0] w_t0;
  tri1 [64:0] w_t1;
  supply0 [64:0] w_s0;
  supply1 [64:0] w_s1;
  generate
    for (gi = 0; gi < 6; gi = gi + 1) begin : g_kinds
      assign w_and = wen[gi] ? wd[gi] : 65'bz;
      assign w_or = wen[gi] ? wd[gi] : 65'bz;
      assign w_t0 = wen[gi] ? wd[gi] : 65'bz;
      assign w_t1 = wen[gi] ? wd[gi] : 65'bz;
      assign w_s0 = wen[gi] ? wd[gi] : 65'bz;
      assign w_s1 = wen[gi] ? wd[gi] : 65'bz;
    end
  endgenerate

  // Mixed strengths + %v readout.
  logic [7:0] m_weak, m_pull, m_strong;
  logic m_pull_en;
  logic [7:0] m_strong_en;
  wire [7:0] w_mix;
  assign (weak0, weak1) w_mix = m_weak;
  assign (pull0, pull1) w_mix = m_pull_en ? m_pull : 8'bz;
  generate
    for (gi = 0; gi < 8; gi = gi + 1) begin : g_mix
      assign (strong0, strong1) w_mix[gi] = m_strong_en[gi] ? m_strong[gi] : 1'bz;
    end
  endgenerate

  // Delayed assign + overlapping partial drivers.
  logic [64:0] p_full;
  logic [31:0] p_lo;
  logic p_lo_en;
  wire [64:0] w_part;
  assign #2 w_part = p_full;
  assign w_part[31:0] = p_lo_en ? p_lo : 32'bz;

  // Reversed alias with multiple drivers.
  wire [64:0] w_rev;
  logic [64:0] r_drv;
  rev_alias u_rev(.port_net(w_rev));
  assign (weak0, weak1) w_rev = r_drv;

  initial begin
    for (int i = 0; i < 16; i++)
      d[i] = {1'b1, 64'h0123_4567_89ab_cde0 + i};
    en = 16'h0001;
    wen = 6'h00;
    for (int i = 0; i < 6; i++)
      wd[i] = 65'h0;
    m_weak = 8'hff;
    m_pull = 8'h0f;
    m_pull_en = 1'b0;
    m_strong = 8'b0000_0100;
    m_strong_en = 8'b0000_0000;
    p_full = 65'h1_aaaa_bbbb_cccc_dddd;
    p_lo = 32'h0;
    p_lo_en = 1'b0;
    r_drv = 65'h1_ffff_ffff_ffff_ffff;
    #5;
    // CHECK: BUS0=10123456789abcde0
    // TWOSTATE: BUS0=10123456789abcde0
    $display("BUS0=%017h", bus);
    // CHECK: KINDS0=zzzzzzzzzzzzzzzzz zzzzzzzzzzzzzzzzz 00000000000000000 1ffffffffffffffff 00000000000000000 1ffffffffffffffff
    // TWOSTATE: KINDS0=00000000000000000 00000000000000000 00000000000000000 1ffffffffffffffff 00000000000000000 1ffffffffffffffff
    $display("KINDS0=%017h %017h %017h %017h %017h %017h", w_and, w_or, w_t0, w_t1, w_s0, w_s1);
    // CHECK: MIX0=ff We1
    // TWOSTATE: MIX0=ff We1
    $display("MIX0=%02h %v", w_mix, w_mix[0]);
    // CHECK: PART0=1aaaabbbbccccdddd
    // TWOSTATE: PART0=1aaaabbbbccccdddd
    $display("PART0=%017h", w_part);
    // CHECK: REV0=00000000000000000
    // TWOSTATE: REV0=00000000000000000
    $display("REV0=%017h", w_rev);

    // Rotate active driver on 16-driver bus; test wand/wor conflict; test pull > weak.
    en = 16'h0080;
    wd[0] = 65'h1_ffff_0000_ffff_0000;
    wd[1] = 65'h1_00ff_00ff_00ff_00ff;
    wen = 6'b000011;
    m_pull_en = 1'b1;
    m_strong_en = 8'b0000_0110;
    #5;
    // CHECK: BUS1=10123456789abcde7
    // TWOSTATE: BUS1=10123456789abcde7
    $display("BUS1=%017h", bus);
    // CHECK: KINDS1=100ff000000ff0000 1ffff00ffffff00ff 1xxff00xxxxff00xx 1xxff00xxxxff00xx
    // TWOSTATE: KINDS1=100ff000000ff0000 1ffff00ffffff00ff 1ffff00ffffff00ff 1ffff00ffffff00ff
    $display("KINDS1=%017h %017h %017h %017h", w_and, w_or, w_t0, w_t1);
    // CHECK: MIX1=0d Pu1 St0 St1
    // TWOSTATE: MIX1=0d Pu1 St0 St1
    $display("MIX1=%02h %v %v %v", w_mix, w_mix[0], w_mix[1], w_mix[2]);

    // Force and release on the 16-driver bus.
    force bus = 65'h0_5555_5555_5555_5555;
    #1;
    // CHECK: FORCED=05555555555555555
    // TWOSTATE: FORCED=05555555555555555
    $display("FORCED=%017h", bus);
    release bus;
    #1;
    // CHECK: RELEASED=10123456789abcde7
    // TWOSTATE: RELEASED=10123456789abcde7
    $display("RELEASED=%017h", bus);
    $finish;
  end
endmodule
