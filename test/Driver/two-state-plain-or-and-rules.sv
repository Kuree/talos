// RUN: talos -O0 --two-state %s -o %t.o0 && %t.o0 +vcd=%t.o0.vcd | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.o3 2>&1 | FileCheck %s --check-prefix=NOWARN --allow-empty
// RUN: %t.o3 +vcd=%t.o3.vcd | FileCheck %s
// RUN: talos -O3 --two-state --vpi=read %s -o %t.vr && %t.vr +vcd=%t.vr.vcd | FileCheck %s
// RUN: talos -O3 --two-state --vpi=full %s -o %t.vf && %t.vf +vcd=%t.vf.vcd | FileCheck %s
// RUN: talos -O3 --two-state --native-scheduler=generic %s -o %t.gen && %t.gen +vcd=%t.gen.vcd | FileCheck %s
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.bc && %t.bc +vcd=%t.bc.vcd | FileCheck %s
// RUN: talos -O3 --two-state --debug-check-wakeups %s -o %t.wk && %t.wk +vcd=%t.wk.vcd | FileCheck %s

// NOWARN-NOT: warning:

// End-to-end check of --two-state shared-net rules across all execution modes:
// plain OR resolution (wire, tri, tri0, wor, trior, variables/functions/loops/
// clocking behind ports), tri1 and pullup release + OR conflict, mixed
// strengths, wide vectors (>64b), part drivers, overlapping destinations,
// net arrays, multi-level ports, interconnect, $countdrivers, force/release,
// VCD dumps, net/driver delays, $typename, and %v.
`timescale 1ns/1ns

module out_reg_drv(input logic en, input logic [3:0] d, output logic [3:0] y);
  always_comb y = en ? d : 'z;
endmodule

module hop_leaf(inout wire [3:0] b, input logic en, input logic [3:0] d);
  assign b = en ? d : 'z;
endmodule

module hop_mid(inout wire [3:0] b, input logic en, input logic [3:0] d);
  hop_leaf leaf(.b(b), .en(en), .d(d));
endmodule

module hop_top(inout wire [3:0] b, input logic en, input logic [3:0] d);
  hop_mid mid(.b(b), .en(en), .d(d));
endmodule

module pair_ports(inout wire p, inout wire q, input logic en);
  assign {p, q} = en ? 2'b10 : 2'bz1;
endmodule

module ic_drv(inout wire [3:0] y, input logic en, input logic [3:0] d);
  assign y = en ? d : 'z;
endmodule

module ic_sink(input wire [3:0] y, output logic [3:0] o);
  assign o = y;
endmodule

module top;
  logic e1 = 0, e2 = 0, clk = 0;
  logic [3:0] d1 = 4'h6, d2 = 4'hc;

  // Verilator matrix: plain wire, tri, tri0, wor, trior, tri1, pullup, weak+strong.
  wire [3:0] w_plain;
  tri [3:0] t_plain;
  tri0 [3:0] t0_plain;
  wor [3:0] wor_plain;
  trior [3:0] tor_plain;
  tri1 [3:0] t1_pulled;
  wire [3:0] w_pullup;
  pullup (w_pullup[0]); pullup (w_pullup[1]);
  pullup (w_pullup[2]); pullup (w_pullup[3]);
  wire [3:0] w_strength;

  assign w_plain = e1 ? d1 : 'z;
  assign w_plain = e2 ? d2 : 'z;
  assign t_plain = e1 ? d1 : 'z;
  assign t_plain = e2 ? d2 : 'z;
  assign t0_plain = e1 ? d1 : 'z;
  assign t0_plain = e2 ? d2 : 'z;
  assign wor_plain = e1 ? d1 : 'z;
  assign wor_plain = e2 ? d2 : 'z;
  assign tor_plain = e1 ? d1 : 'z;
  assign tor_plain = e2 ? d2 : 'z;
  assign t1_pulled = e1 ? d1 : 'z;
  assign t1_pulled = e2 ? d2 : 'z;
  assign w_pullup = e1 ? d1 : 'z;
  assign w_pullup = e2 ? d2 : 'z;
  assign (strong0, strong1) w_strength = e1 ? d1 : 'z;
  assign (weak0, weak1) w_strength = e2 ? d2 : 'z;

  // Plain wire driven via variable output ports, function, loop, clocking output.
  wire [3:0] w_portvar;
  out_reg_drv pv1(e1, d1, w_portvar);
  out_reg_drv pv2(e2, d2, w_portvar);

  function automatic logic [3:0] mask_fn(logic e, logic [3:0] x);
    logic [3:0] r;
    r = 'z;
    for (int i = 0; i < 4; i++)
      if (e) r[i] = x[i];
    return r;
  endfunction
  wire [3:0] w_fn;
  assign w_fn = mask_fn(e1, d1);
  assign w_fn = mask_fn(e2, d2);

  wire [3:0] w_clk;
  assign w_clk = e1 ? d1 : 'z;
  clocking cb @(posedge clk);
    output w_clk;
  endclocking

  // Wide vector (>64 bits) plain wire and tri1, plus part drivers.
  wire [79:0] wide_w;
  tri1 [79:0] wide_t1;
  assign wide_w = e1 ? {16'h0006, 64'h0000_0000_0000_0006} : 'z;
  assign wide_w = e2 ? {16'h000c, 64'h0000_0000_0000_000c} : 'z;
  assign wide_t1 = e1 ? {16'h0006, 64'h0000_0000_0000_0006} : 'z;
  assign wide_t1 = e2 ? {16'h000c, 64'h0000_0000_0000_000c} : 'z;

  wire [7:0] parts;
  assign parts[3:0] = e1 ? d1 : 'z;
  assign parts[3:0] = e2 ? d2 : 'z;
  assign parts[7:4] = e1 ? d2 : 'z;
  assign parts[7:4] = e2 ? d1 : 'z;

  // Overlapping destinations over tran and inout ports.
  wire pa, pb;
  tran tp(pa, pb);
  assign {pa, pb} = e1 ? 2'b10 : 2'bz1;
  wire pp;
  pair_ports ppu(pp, pp, e1);

  // Unpacked array of nets and 3-level port hierarchy.
  wire [3:0] arr [0:1];
  assign arr[0] = e1 ? d1 : 'z;
  assign arr[0] = e2 ? d2 : 'z;
  assign arr[1] = e1 ? d2 : 'z;
  assign arr[1] = e2 ? d1 : 'z;

  wire [3:0] deep;
  hop_top h1(deep, e1, d1);
  hop_top h2(deep, e2, d2);

  // Interconnect shared net.
  interconnect ic;
  logic [3:0] ic_obs;
  ic_drv ic1(ic, e1, d1);
  ic_drv ic2(ic, e2, d2);
  ic_sink ics(ic, ic_obs);

  // Scalar net for $countdrivers.
  wire w_cd;
  assign w_cd = e1 ? 1'b1 : 1'bz;
  assign w_cd = e2 ? 1'b0 : 1'bz;

  // Net and driver delays.
  wire [3:0] #2 d_net;
  wire [3:0] d_drv;
  assign d_net = e1 ? d1 : 'z;
  assign d_net = e2 ? d2 : 'z;
  assign #(2, 3, 4) d_drv = e1 ? d1 : 'z;
  assign #(2, 3, 4) d_drv = e2 ? d2 : 'z;

  // Plain wire driven by conditional gate (single two-state driver, no banks).
  wire w_buf;
  bufif1 (w_buf, d1[1], e1);
  bufif1 (w_buf, d2[2], e2);

  // Undriven nets preserve declared type for %v and $typename.
  wire u_w;
  tri0 u_t0;
  tri1 u_t1;

  logic cd_ret, cd_forced;
  integer cd_multi, cd_n0, cd_n1, cd_nx;
  string vcd_path;

  task automatic sample(string tag);
    #1 $display("%s plain=%h,%h,%h,%h,%h pull=%h,%h str=%h pv=%h fn=%h wide=%h,%h/%h,%h parts=%h ov=%b%b,%b arr=%h,%h deep=%h ic=%h",
                tag, w_plain, t_plain, t0_plain, wor_plain, tor_plain,
                t1_pulled, w_pullup, w_strength, w_portvar, w_fn,
                wide_w[79:64], wide_w[15:0], wide_t1[79:64], wide_t1[15:0],
                parts, pa, pb, pp, arr[0], arr[1], deep, ic_obs);
  endtask

  initial begin
    if ($value$plusargs("vcd=%s", vcd_path)) begin
      $dumpfile(vcd_path);
      $dumpvars(1, top);
    end
    $display("types %v %v %v %s", u_w, u_t0, u_t1, $typename(w_plain));
    // CHECK: types HiZ Pu0 Pu1 logic[3:0]

    {e1, e2} = 2'b10; sample("A");
    // CHECK: A plain=6,6,6,6,6 pull=6,6 str=6 pv=6 fn=6 wide=0006,0006/0006,0006 parts=c6 ov=00,1 arr=6,c deep=6 ic=6
    {e1, e2} = 2'b01; sample("B");
    // CHECK: B plain=c,c,c,c,c pull=c,c str=c pv=c fn=c wide=000c,000c/000c,000c parts=6c ov=11,1 arr=c,6 deep=c ic=c
    {e1, e2} = 2'b11; sample("AB");
    // CHECK: AB plain=e,e,e,e,e pull=e,e str=6 pv=e fn=e wide=000e,000e/000e,000e parts=ee ov=00,1 arr=e,e deep=e ic=e
    {e1, e2} = 2'b00; sample("C");
    // CHECK: C plain=0,0,0,0,0 pull=f,f str=0 pv=0 fn=0 wide=0000,0000/ffff,ffff parts=00 ov=11,1 arr=0,0 deep=0 ic=0

    // Clocking output on plain wire ORs with continuous driver without warning.
    e1 = 1; #1 clk = 1; cb.w_clk <= 4'h9;
    #1 $display("clk %h buf=%b", w_clk, w_buf);
    // CHECK: clk f buf=1

    // $countdrivers + force/release on plain wire and tri1.
    e1 = 1; e2 = 1; #1;
    cd_ret = $countdrivers(w_cd, cd_forced, cd_multi, cd_n0, cd_n1, cd_nx);
    $display("cd %b f=%b m=%0d n=%0d,%0d,%0d", cd_ret, cd_forced, cd_multi, cd_n0, cd_n1, cd_nx);
    // CHECK: cd 1 f=0 m=2 n=1,1,0
    force w_plain = 4'h9;
    force t1_pulled = 4'h5;
    #1 $display("force %h %h", w_plain, t1_pulled);
    // CHECK: force 9 5
    release w_plain;
    release t1_pulled;
    #1 $display("rel %h %h", w_plain, t1_pulled);
    // CHECK: rel e e

    // Delays on net and drivers.
    {e1, e2} = 2'b00; #10;
    e1 = 1;
    #1 $display("del1 %h %h", d_net, d_drv);
    // CHECK: del1 0 0
    #2 $display("del3 %h %h", d_net, d_drv);
    // CHECK: del3 6 6
    $finish;
  end
endmodule
