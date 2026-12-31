// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.5.3, 25.5.4: a constant select of a modport
// concatenation or replication wakes always_comb only when the selected bits
// change, including across part boundaries, through functions and virtual
// interfaces, and for variables and ascending ranges. An operand that is a
// packed array of vectors stays whole. A function call in an operand is made
// once for each read.
// CHECK: net=2:1,3:3,5:0,
// CHECK-NEXT: mid=3:1,4:3,
// CHECK-NEXT: fn=2:1,3:3,5:0,
// CHECK-NEXT: vif=2:1,3:3,5:0,
// CHECK-NEXT: var=2:1,3:3,5:0,
// CHECK-NEXT: asc=2:1,4:3,
// CHECK-NEXT: rep=3:1,
// CHECK-NEXT: uns=2:3,
// CHECK-NEXT: rw=2:2,3:2,w=01101001
// CHECK-NEXT: pack=2:3,
// CHECK-NEXT: call=444,1

interface NetIf;
  wire [7:0] w;
  modport rd(input .alias_w({w[6:5], w[3:2]}), input .rep({2{w[3:2]}}));
endinterface

interface VifIf;
  wire [7:0] w;
  modport rd(input .alias_w({w[6:5], w[3:2]}));
endinterface

interface VarIf;
  bit [7:0] w;
  logic signed [1:0] a;
  bit signed [1:0] b;
  modport rd(input .alias_w({w[6:5], w[3:2]}), input .pair({a, b}));
  modport rw(output .wr({w[6:5], w[3:2]}), input .rd({w[6:5], w[3:2]}));
endinterface

interface AscIf;
  wire [0:7] w;
  modport rd(input .alias_w({w[1:2], w[5:6]}));
endinterface

interface PackIf;
  bit [3:0][3:0] data;
  bit pad;
  bit [3:0] calls;
  typedef bit [3:0][3:0] Nibbles;
  function automatic Nibbles sample(input bit x);
    calls = calls + 1;
    return {4{calls}};
  endfunction
  modport rd(input .p({pad, data}), input .called({pad, sample(pad)}));
endinterface

module pack_reader(PackIf.rd b);
  string pack_log = "", call_log = "";
  always_comb
    if ($time) pack_log = {pack_log, $sformatf("%0d:%0h,", $time, b.p[13:2])};
  initial #2 call_log = $sformatf("%h", b.called[13:2]);
endmodule

module net_reader(NetIf.rd b);
  string net_log = "", mid_log = "", fn_log = "", rep_log = "";

  function automatic logic [1:0] get_lo();
    return b.alias_w[1:0];
  endfunction

  always_comb
    if ($time) net_log = {net_log, $sformatf("%0d:%0d,", $time, b.alias_w[1:0])};
  always_comb
    if ($time) mid_log = {mid_log, $sformatf("%0d:%0d,", $time, b.alias_w[2:1])};
  always_comb
    if ($time) fn_log = {fn_log, $sformatf("%0d:%0d,", $time, get_lo())};
  always_comb
    if ($time) rep_log = {rep_log, $sformatf("%0d:%0d,", $time, b.rep[0])};
endmodule

module var_reader(VarIf.rd b);
  string var_log = "", uns_log = "";
  always_comb
    if ($time) var_log = {var_log, $sformatf("%0d:%0d,", $time, b.alias_w[1:0])};
  always_comb
    if ($time) uns_log = {uns_log, $sformatf("%0d:%0d,", $time, b.pair[1:0])};
endmodule

module var_rw(VarIf.rw b, input bit [1:0] x);
  string rw_log = "";
  always_comb begin
    b.wr[3:2] = x;
    if ($time) rw_log = {rw_log, $sformatf("%0d:%0d,", $time, b.rd[1:0])};
  end
endmodule

module asc_reader(AscIf.rd b);
  string asc_log = "";
  always_comb
    if ($time) asc_log = {asc_log, $sformatf("%0d:%0d,", $time, b.alias_w[1:0])};
endmodule

module top;
  NetIf ni(), ni_mid(), ni_rep();
  VifIf vfi();
  VarIf vi(), vi_rw();
  AscIf ai();

  net_reader u_net(ni);
  net_reader u_mid(ni_mid);
  net_reader u_rep(ni_rep);
  var_reader u_var(vi);
  bit [1:0] rw_x = 0;
  var_rw u_rw(vi_rw, rw_x);
  asc_reader u_asc(ai);
  PackIf pi();
  pack_reader u_pack(pi);

  virtual VifIf.rd v = vfi;
  string vif_log = "";
  always_comb
    if ($time) vif_log = {vif_log, $sformatf("%0d:%0d,", $time, v.alias_w[1:0])};

  bit [7:0] s_net = 0, s_mid = 0, s_rep = 0;
  bit [0:7] s_asc = 0;
  assign ni.w = s_net;
  assign vfi.w = s_net;
  assign ni_mid.w = s_mid;
  assign ni_rep.w = s_rep;
  assign ai.w = s_asc;

  initial begin
    vi.a = 0;
    vi.b = 0;
    #1 begin
      s_net = 8'd1;
      s_mid = 8'b0100_0100;
      s_rep = 8'b1110_0000;
      vi.w = 8'd1;
      pi.pad = 1'b1;
      vi.a = -2'sd1;
      vi_rw.w[0] = 1'b1;
      s_asc = 8'b0100_0000;
    end
    #1 begin
      s_net = 8'd5;
      s_mid = 8'b0100_0100;
      s_rep = 8'b1110_1000;
      vi.w = 8'd5;
      pi.data = 16'd12;
      vi.b = -2'sd1;
      vi_rw.w[3:2] = 2'd2;
      s_asc = 8'b0100_0010;
    end
    #1 begin
      s_net = 8'd13;
      s_mid = 8'b0100_1100;
      s_rep = 8'b1110_1100;
      vi.w = 8'd13;
      pi.pad = 1'b0;
      rw_x = 2'd3;
      s_asc = 8'b0110_0010;
    end
    #1 begin
      s_net = 8'd77;
      s_mid = 8'b0110_1100;
      vi.w = 8'd77;
      s_asc = 8'b0110_0110;
    end
    #1 begin
      s_net = 8'd0;
      s_mid = 8'b0010_1000;
      vi.w = 8'd0;
    end
    #1 begin
      $display("net=%s", u_net.net_log);
      $display("mid=%s", u_mid.mid_log);
      $display("fn=%s", u_net.fn_log);
      $display("vif=%s", vif_log);
      $display("var=%s", u_var.var_log);
      $display("asc=%s", u_asc.asc_log);
      $display("rep=%s", u_rep.rep_log);
      $display("uns=%s", u_var.uns_log);
      $display("rw=%sw=%b", u_rw.rw_log, vi_rw.w);
      $display("pack=%s", u_pack.pack_log);
      $display("call=%s,%0d", u_pack.call_log, pi.calls);
      $finish(0);
    end
  end
endmodule
