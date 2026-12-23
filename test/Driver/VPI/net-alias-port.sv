// A port whose net an alias joins with other nets of the module keeps its own
// net as its low connection (IEEE 1800-2023 10.11, 37.14).

// RUN: %target_clang %target_pic -c %S/Inputs/net-alias-port.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

module one_port(inout wire c);
  wire z;
  alias z = c;
endmodule
module two_ports(input wire [3:0] in, output wire [3:0] out);
  wire [3:0] middle;
  alias middle = in;
  alias out = middle;
endmodule
module renamed_port(.p(z));
  inout z;
  wire z, w;
  alias w = z;
endmodule
module chained(inout wire a, b);
  wire x, y;
  alias a = x = y = b;
endmodule

module top;
  wire k = 1, l = 0, p = 1, q;
  wire [3:0] v = 4'b1010, o;
  one_port one(k);
  two_ports both(v, o);
  renamed_port renamed(l);
  chained chain(p, q);
  import "DPI-C" context function void walk();
  initial begin
    #1 $display("%b %b %b %b", one.z, o, renamed.w, q);
    walk();
    $finish(0);
  end
endmodule

// CHECK: 1 1010 0 1
// CHECK-NEXT: c low top.one.c=1 high top.k=1
// CHECK-NEXT: in low top.both.in=1010 high top.v=1010
// CHECK-NEXT: out low top.both.out=1010 high top.o=1010
// CHECK-NEXT: p low top.renamed.z=0 high top.l=0
// CHECK-NEXT: a low top.chain.a=1 high top.p=1
// CHECK-NEXT: b low top.chain.b=1 high top.q=1
