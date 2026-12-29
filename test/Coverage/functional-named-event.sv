// RUN: %talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: %talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: %talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: %talos --std=1800-2023 -O3 --vpi=read %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s

// IEEE 1800-2023 19.3, 19.4, 15.5.5.1, 9.4.2: covergroups sampled by named
// events (module, class, interface, virtual interface, formal, merged, with
// iff, compound event lists, repeated same-slot triggers, -> and ->>, and
// type_option.strobe).

// CHECK: basic=100
// CHECK-NEXT: multi=100
// CHECK-NEXT: nb=100
// CHECK-NEXT: strobe=50
// CHECK-NEXT: iff_compound=100
// CHECK-NEXT: cls=50 50
// CHECK-NEXT: iface=100 100
// CHECK-NEXT: formal=50 50
// CHECK-NEXT: merged=50
// CHECK-NOT: {{.}}

interface bus_if;
  event tick;
  int data;
endinterface

class Holder;
  event ev;
  int x;
  covergroup cg @(ev);
    option.per_instance = 1;
    cp: coverpoint x {
      bins b1 = {1};
      bins b2 = {2};
    }
  endgroup
  function new();
    cg = new;
  endfunction
endclass

module top;
  event e_basic, e_multi, e_nb, e_strobe, e_cmp, e_f1, e_f2, e_m1, e_m2, e_m3;
  bit clk = 0;
  bit en = 0;
  int v = 0;
  bus_if bus();
  virtual bus_if vif = bus;

  covergroup cg_basic @(e_basic);
    cp: coverpoint v { bins zero = {0}; }
  endgroup

  covergroup cg_multi @(e_multi);
    cp: coverpoint v { bins b1 = {1}; bins b2 = {2}; }
  endgroup

  covergroup cg_nb @(e_nb);
    cp: coverpoint v { bins b3 = {3}; }
  endgroup

  covergroup cg_strobe @(e_strobe);
    type_option.strobe = 1;
    cp: coverpoint v { bins b10 = {10}; bins b20 = {20}; }
  endgroup

  covergroup cg_compound @(e_cmp iff en or posedge clk);
    cp: coverpoint v { bins b1 = {1}; bins b2 = {2}; }
  endgroup

  covergroup cg_if @(bus.tick);
    cp: coverpoint bus.data { bins d1 = {11}; bins d2 = {22}; }
  endgroup

  covergroup cg_vif @(vif.tick);
    cp: coverpoint vif.data { bins d1 = {11}; bins d2 = {22}; }
  endgroup

  covergroup cg_fval(event ev) @(ev);
    cp: coverpoint v { bins b1 = {1}; bins b2 = {2}; }
  endgroup

  covergroup cg_fref(ref event ev, ref int x) @(ev);
    cp: coverpoint x { bins b1 = {1}; bins b2 = {2}; }
  endgroup

  covergroup cg_merged @(e_m1);
    cp: coverpoint v { bins b1 = {1}; bins b2 = {2}; }
  endgroup

  cg_basic g_basic = new;
  cg_multi g_multi = new;
  cg_nb g_nb = new;
  cg_strobe g_strobe = new;
  cg_compound g_compound = new;
  cg_if g_if;
  cg_vif g_vif;
  cg_fval g_fval;
  cg_fref g_fref;
  cg_merged g_merged;
  Holder h1, h2;

  initial begin
    g_if = new;
    g_vif = new;
    g_fval = new(e_f1);
    g_fref = new(e_f2, v);
    e_m1 = e_m2;
    g_merged = new;
    h1 = new;
    h2 = new;

    #1;
    v = 0;
    -> e_basic;
    $display("basic=%0d", int'(g_basic.get_coverage()));

    v = 1; -> e_multi;
    v = 2; -> e_multi;
    $display("multi=%0d", int'(g_multi.get_coverage()));

    v <= 3;
    ->> e_nb;
    #1;
    $display("nb=%0d", int'(g_nb.get_coverage()));

    v = 10; -> e_strobe;
    v = 20; -> e_strobe;
    #1;
    $display("strobe=%0d", int'(g_strobe.get_coverage()));

    v = 1; en = 0; -> e_cmp;
    en = 1; -> e_cmp;
    v = 2; clk = 1;
    $display("iff_compound=%0d", int'(g_compound.get_coverage()));

    h1.x = 1; -> h1.ev;
    h2.x = 2; -> h2.ev;
    $display("cls=%0d %0d", int'(h1.cg.get_inst_coverage()),
             int'(h2.cg.get_inst_coverage()));

    bus.data = 11; -> bus.tick;
    bus.data = 22; -> vif.tick;
    $display("iface=%0d %0d", int'(g_if.get_coverage()),
             int'(g_vif.get_coverage()));

    v = 1; -> e_f1;
    v = 2; -> e_f2;
    $display("formal=%0d %0d", int'(g_fval.get_coverage()),
             int'(g_fref.get_coverage()));

    v = 1; -> e_m2;
    v = 2; e_m1 = e_m3; -> e_m3;
    $display("merged=%0d", int'(g_merged.get_coverage()));
    $finish(0);
  end
endmodule
