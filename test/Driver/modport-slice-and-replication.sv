// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// The two copies name disjoint parts of d. The slice has two missing
// positions (9.2.2.2.1, 11.5.1, 11.4.12.1).
interface Bus;
  bit [3:0] d;
  logic flag = 1;
  modport rd(input .p(d[5:2]), .q({2{d}}), .mix({flag, d[5:2]}));
endinterface
module Read(Bus.rd x);
  string slice, rep, called;
  function automatic bit [3:0] upper();
    return x.p;
  endfunction
  function automatic bit [1:0] wrap();
    return x.q[4:3];
  endfunction
  always_comb if ($time) slice = {slice, $sformatf("%0t=%h ", $time, x.p)};
  always_comb if ($time) called = {called, $sformatf("%0t=%h ", $time, upper())};
  always_comb if ($time) rep = {rep, $sformatf("%0t=%h ", $time, wrap())};
  // Missing positions in d are zero even beside a four-state operand.
  initial #5 $display("mix %b %b", x.mix, x.mix[4:1]);
endmodule
module top;
  Bus i();
  Read r(i);
  initial begin
    #1 i.d = 2;
    #1 i.d = 3;
    #1 i.d = 7;
    #1 i.d = 15;
    #2 $display("[%s][%s][%s]", r.slice, r.called, r.rep);
  end
endmodule

// CHECK: mix 10011 1001
// CHECK-NEXT: [3=1 4=3 ][3=1 4=3 ][2=2 4=3 ]
