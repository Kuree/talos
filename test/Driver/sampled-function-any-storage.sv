// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A function that $past or $changed calls reads the sampled value of every
// kind of storage, and before the first tick the declared one (IEEE 1800-2023
// 16.5.1, 16.9.3). All writes happen in the time step of the clock, before it.
interface ifc;
  int m = 23;
  function automatic int get(); return m; endfunction
  modport mp(input .e(m));
endinterface

class base;
  int p = 5;
  static int s = 19;
  function int get(); return p; endfunction
  virtual function int vget(); return p; endfunction
endclass
class derived extends base;
  virtual function int vget(); return p + 100; endfunction
endclass

module viewer(ref int r, input bit clk);
  function automatic int f(); return r; endfunction
  always @(posedge clk) $display("ref %0d %0d", $past(f()), $changed(f()));
endmodule

module top;
  bit clk;
  int a[4] = '{3, 4, 5, 6};
  int m[string] = '{"a": 33, "b": 34};
  ifc other(), chosen();
  virtual ifc vi = chosen;
  virtual ifc.mp vm = chosen;
  base h;
  derived d;
  viewer u(a[2], clk);

  function automatic int element(int i); return a[i]; endfunction
  function automatic int key(string k); return m[k]; endfunction
  function automatic int member(); return vi.m; endfunction
  function automatic int called(); return vi.get(); endfunction
  function automatic int expression(); return vm.e; endfunction
  function automatic int prop(); return h.p; endfunction
  function automatic int method(); return h.get(); endfunction
  function automatic int overridden(); return h.vget(); endfunction
  function automatic int shared(); return h.s; endfunction
  int ticks;
  always @(posedge clk) begin
    $display("static %0d %0d %0d", $past(element(1)), $past(key("b")),
             $past(shared()));
    $display("interface %0d %0d %0d %0d", $past(member()), $past(called()),
             $past(expression()), $past($past(member())));
    // An object has no declared value.
    if (ticks++ > 0)
      $display("object %0d %0d %0d", $past(prop()), $past(method()),
               $past(overridden()));
  end

  initial begin
    d = new;
    h = d;
    #1;
    for (int i = 1; i <= 3; i++) begin
      #1 a[1] = 10 * i; a[2] = 10 * i + 1; m["b"] = 10 * i + 2;
      other.m = -1; chosen.m = 10 * i + 3; h.p = 10 * i + 4; base::s = 10 * i + 5;
      clk = 1;
      #1 clk = 0;
    end
  end
endmodule

// CHECK-DAG: ref 5 0
// CHECK-DAG: static 4 34 19
// CHECK-DAG: interface 23 23 23 23
// CHECK-DAG: ref 5 1
// CHECK-DAG: static 4 34 19
// CHECK-DAG: interface 23 23 23 23
// CHECK-DAG: object 5 5 105
// CHECK-DAG: ref 11 1
// CHECK-DAG: static 10 12 15
// CHECK-DAG: interface 13 13 13 23
// CHECK-DAG: object 14 14 114
