// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// A read through a function and a direct read name the same member (9.2.2.2.1).
typedef struct packed { bit [3:0] hi, lo; } Pair;
interface Bus;
  bit [3:0] a, b;
  modport rd(input .p(Pair'{a, b}));
endinterface
module Read(Bus.rd x);
  function automatic bit [3:0] upper();
    return x.p.hi;
  endfunction
  string called, direct;
  always_comb if ($time) called = {called, $sformatf("%0t=%h ", $time, upper())};
  always @* if ($time) direct = {direct, $sformatf("%0t=%h ", $time, x.p.hi)};
endmodule
module top;
  Bus i();
  Read r(i);
  initial begin
    #1 i.b = 1;
    #1 i.a = 1;
    #1 i.b = 3;
    #1 i.a = 9;
    #1 $display("[%s][%s]", r.called, r.direct);
  end
endmodule

// CHECK: [2=1 4=9 ][2=1 4=9 ]
