// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A virtual interface is a variable. A modport on a port and a hierarchical
// name refer directly to the instance signal (25.9, 9.4.2.2).
interface I;
  int s;
  bit clk;
  clocking cb @(posedge clk); input s; endclocking
  modport rd(input s);
endinterface
module Reader(I.rd r, output int z);
  always_comb z=r.s;
endmodule
class K #(int A);
  static int n;
  static function int f(); return n; endfunction
endclass
package U;
  int g;
  function automatic int f(int d); return g+d; endfunction
endpackage

module top;
  I u(), w();
  virtual I v=u, va[2]='{u,w}, bad;
  int i,d,port_value,hier,star,comb,bs,bc,sample,explicit_sample,events,edges;
  int ps,pc,ks,kc,guard;
  Reader reader(u,port_value);
  always @* hier=$root.top.u.s;
  initial #0 forever @* star=v.s;
  always_comb comb=v.s;
  initial #0 forever @* bs=va[i].s;
  always_comb bc=va[i].s;
  always_comb if (bad!=null) guard=bad.s;
  always_comb sample=v.cb.s;
  initial begin @(v.cb); explicit_sample=v.cb.s; end
  always @(v.s,d) events++;
  always @(posedge v.clk) edges++;
  initial #0 forever @* ps=U::f(d);
  always_comb pc=U::f(d);
  initial #0 forever @* ks=K#(1)::n;
  always_comb kc=K#(1)::f();

  task automatic show();
    #1 $display("%0d %0d | %0d %0d | %0d %0d | %0d %0d | %0d %0d",
                port_value,hier,star,comb,bs,bc,sample,explicit_sample,events,edges);
  endtask
  initial begin
    #1 u.s=3; U::g=2; K#(2)::n=4; show();
    u.clk=1; w.s=8; show();
    $display("function %0d %0d %0d %0d",ps,pc,ks,kc);
    i=1; d=4; K#(1)::n=5; show();
    $display("function %0d %0d %0d %0d",ps,pc,ks,kc);
    v=w; va[0]=w; show();
    w.s=9; show();
    va[1]=u; show();
    $finish(0);
  end
endmodule

// CHECK: 3 3 | 0 0 | 0 0 | 0 0 | 1 0
// CHECK-NEXT: 3 3 | 0 0 | 0 0 | 0 3 | 1 1
// CHECK-NEXT: function 0 2 0 0
// CHECK-NEXT: 3 3 | 0 0 | 8 8 | 0 3 | 2 1
// CHECK-NEXT: function 6 6 5 5
// CHECK-NEXT: 3 3 | 8 8 | 8 8 | 0 3 | 3 1
// CHECK-NEXT: 3 3 | 8 8 | 8 8 | 0 3 | 4 1
// CHECK-NEXT: 3 3 | 8 8 | 3 3 | 0 3 | 4 1
