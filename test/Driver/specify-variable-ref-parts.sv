// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

typedef struct packed {logic [1:0] hi,lo;} pair_t;
class Writer;
  function void put(ref pair_t t, input int i);
    t.lo = 3;
    t.hi[i] = 1;
    t.hi[1] = 1;
  endfunction
endclass
module dut(input wire a, output pair_t y='0);
  Writer w=new;
  always @(posedge a) w.put(y,0);
  specify
    (a *> y[1:0])=3;
    (a *> y[3:2])=6;
  endspecify
endmodule
module top;
  bit a;
  wire [3:0] y;
  dut u(a,y);
  initial begin
    #5 a=1;
    #4 $display("%b",y);
    #3 $display("%b",y);
  end
endmodule

// CHECK: 0011
// CHECK-NEXT: 1111
