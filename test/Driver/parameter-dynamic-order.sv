// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.20.2: the value of a parameter can read other parameters. One
// of a dynamic type has storage, which is written after that of each parameter
// that it reads, wherever they are declared and also through functions.
class Reader #(int d[] = '{1});
  static int twice = d[0] * 2;
  localparam int own[$] = {d[0], 100};
  static function int get(int i); return d[i]; endfunction
endclass
class Source;
  localparam int t[] = '{5, 6};
  typedef Reader#(t) R;
endclass
class Derived #(int d[] = '{7, 8, 9}) extends Reader#(d);
endclass
class Scale #(int d[] = '{1});
  localparam int e[] = '{d[0] * 10};
endclass
class Outer #(int d[] = '{1});
  typedef Scale#('{d[0] + 1}) S;
  static function int first(); return S::e[0]; endfunction
  localparam int via[string] = '{"x": S::e[0]};
endclass
package pack;
  localparam int t[] = '{3, 4};
  localparam int u[] = '{t[1], t[0]};
endpackage
interface Bus #(parameter int q[] = '{0});
  localparam int r[] = '{q[0] + 1};
endinterface
module leaf #(parameter int p[] = '{0});
  localparam int z[] = '{p[0] + 1};
  Bus #(z) bus();
  int s = bus.r[0];
  // CHECK-DAG: top.x[0].l 20 21 22 22
  // CHECK-DAG: top.x[1].l 21 22 23 23
  initial $display("%m %0d %0d %0d %0d", p[0], z[0], bus.r[0], s);
endmodule
module top;
  localparam int k[] = '{8, 9};
  typedef Reader#(k) K;
  localparam int o[] = '{Outer#('{2})::via["x"]};
  localparam int f[] = '{Outer#('{3})::first()};
  const int c = f[0];
  // CHECK-DAG: class 6 9 10 16
  initial $display("class %0d %0d %0d %0d", Source::R::get(1), K::get(1),
                   Source::R::twice, K::twice);
  // CHECK-DAG: base 14 7 100
  initial $display("base %0d %0d %0d", Derived#()::twice, Derived#()::own[0],
                   Derived#()::own[1]);
  // CHECK-DAG: function 30 40 40
  initial $display("function %0d %0d %0d", o[0], f[0], c);
  // CHECK-DAG: package 4 3
  initial $display("package %0d %0d", pack::u[0], pack::u[1]);
  for (genvar i = 0; i < 2; i++) begin : x
    localparam int g[] = '{i + 20};
    leaf #(g) l();
  end
endmodule
