// RUN: %target_clang %target_pic -c %S/Inputs/vpi-array-port.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos --top=top --vpi=read -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines
// RUN: talos --top=top --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines
module inner(input var int q[$]);
  int n;
  always_comb n = q.size();
endmodule

module outer(input var int q[$], input var int a[string]);
  inner v(q);
  int n;
  always_comb n = a.num();
endmodule

module writes(output var int o[$]);
  initial o = '{1, 2, 3, 4};
endmodule

// A port of an array type has its own name and its own object, also where it
// could be the variable it connects to (IEEE 1800-2023 23.3.3.2, 37.14).
module top;
  import "DPI-C" context function void probe();
  int q[$] = '{1, 2}, o[$];
  int a[string];
  outer u(q, a);
  writes w(o);
  initial begin
    a["x"] = 1;
    #1 q.push_back(3);
    #1 probe();
  end

  // CHECK: name vpiRegArray top.q arraytype=4 size=3
  // CHECK: name vpiRegArray top.u.q arraytype=4 size=3
  // CHECK: name vpiRegArray top.u.v.q arraytype=4 size=3
  // CHECK: name vpiRegArray top.a arraytype=3 size=1
  // CHECK: name vpiRegArray top.u.a arraytype=3 size=1
  // CHECK: name vpiRegArray top.o arraytype=4 size=4
  // CHECK: name vpiRegArray top.w.o arraytype=4 size=4
  // CHECK: port a
  // CHECK:   high vpiRegArray top.a arraytype=3 size=1
  // CHECK:   low vpiRegArray top.u.a arraytype=3 size=1
  // CHECK: port q
  // CHECK:   high vpiRegArray top.q arraytype=4 size=3
  // CHECK:   low vpiRegArray top.u.q arraytype=4 size=3
endmodule
