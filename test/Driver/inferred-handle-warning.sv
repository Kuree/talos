// RUN: talos -emit-sim %s -o %t 2>&1 | FileCheck %s --implicit-check-not='warning:'

interface I;
  int s;
endinterface
class C;
  int x, y;
endclass
module top;
  I u();
  virtual I v=u;
  C p=new;
  int a,b,c,d;
  function automatic C get(); return p; endfunction
  function automatic int read(); return p.y; endfunction

  always_comb a = p.x + p.y;
  always_latch if (d) b = read();
  always @* c = v.s + p.x;
  initial @* $display("%0d",get().x);

  // No warning for a pure target, timing control or assertion action.
  always @* p.y = d;
  always @(v.s,d) $display("%0d",p.x);
  initial @* begin @(p.x) $display("%0d",d); end
  initial @* assert (d>=0) $display("%0d",v.s);
  always_comb assert (d>=0) $display("%0d",p.y);
endmodule

// CHECK-DAG: inferred-handle-warning.sv":17:19): warning: this always_comb runs only once, because it does not react to changes of 'p.x'
// CHECK-DAG: inferred-handle-warning.sv":15:41): warning: always_latch does not react to changes of 'p.y'
// CHECK-DAG: inferred-handle-warning.sv":19:17): warning: @* does not react to changes of 'v.s'
// CHECK-DAG: inferred-handle-warning.sv":20:29): warning: this block never runs, because it does not react to changes of 'get().x'
