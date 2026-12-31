// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A variable index into a modport expression can name an output or inout
// argument, the destination of $sscanf, or a string of which one character is
// written (IEEE 1800-2023 6.16, 13.5, 21.3.4.3, 25.5.4).

typedef logic [7:0] Pair[2];
typedef string Names[2];

interface Bus;
  logic [7:0] c = 1, d = 2;
  string s = "abc", t = "def";
  modport drv(output .q(Pair'{c, d}), output .p({c, d}), output .z(Names'{s, t}));
endinterface

module Drive(Bus.drv x);
  int i = 1, n, calls;
  task five(output logic [7:0] v);
    v = 5;
  endtask
  task invert(inout logic v);
    v = ~v;
  endtask
  task automatic nibble(inout logic [3:0] v);
    v = v + 1;
  endtask
  function int next();
    calls++;
    return calls & 1;
  endfunction
  initial begin
    #1 invert(x.p[i]);
    $display("%h", x.p);
    n = $sscanf("3", "%h", x.q[i]);
    $display("%h %0d", x.p, n);
    five(x.q[i]);
    $display("%h", x.p);
    five(x.q[i + 1]);
    invert(x.p[16 + i]);
    $display("%h", x.p);
    nibble(x.p[i + 5 +: 4]);
    $display("%h", x.p);
    five(x.q[next()]);
    $display("%h %0d", x.p, calls);
    x.z[i][0] = "o";
    x.z[1 - i][2] = "x";
    x.z[i][7] = "y";
    x.z[i + 1][0] = "z";
    $display("%s %s", x.z[0], x.z[1]);
  end
endmodule

module top;
  Bus i();
  Drive drive(i);
endmodule

// CHECK: 0100
// CHECK-NEXT: 0103 1
// CHECK-NEXT: 0105
// CHECK-NEXT: 0105
// CHECK-NEXT: 0145
// CHECK-NEXT: 0105 1
// CHECK-NEXT: abx oef
