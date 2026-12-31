// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.1.4, 21.2.3, 25.5: a modport item names a net of its
// interface, and so does a member of a virtual interface (25.9). The function
// that selects the bit runs again only when its input changes, as for a net of
// the module itself.
interface bus;
  wire [1:0] w = 2'b10;
  modport rd(input w);
endinterface
module sub (bus.rd u);
  bit i;
  function automatic bit pick(input bit v);
    $display("I %0d", v);
    return v;
  endfunction
  initial begin
    $monitor("%0d %v", $time, u.w[pick(i)]);
    #1;
    #1 i = 1;
    #1 $display("END");
    $finish(0);
  end
endmodule
module top;
  bus b ();
  sub s (b);
  virtual bus v = b;
  bit i;
  function automatic bit pick(input bit x);
    $display("V %0d", x);
    return x;
  endfunction
  initial $fmonitor(1, "%0d virtual %v", $time, v.w[pick(i)]);
endmodule

// CHECK-DAG: I 0
// CHECK-DAG: 0 St0
// CHECK-DAG: V 0
// CHECK-DAG: 0 virtual St0
// CHECK-NOT: {{^[IV] }}
// CHECK: I 1
// CHECK-NEXT: 2 St1
// CHECK-NEXT: END
