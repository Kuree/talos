// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 25.5.4: an index call in a modport input expression runs at
// each read of the port rather than binding permanently to the elaborated
// offset.
interface bus_print;
  bit [3:0] data = 4'b0010;
  function automatic int ix(int n);
    $write("M");
    return n;
  endfunction
  modport rd(input .pick(data[ix(1)]));
endinterface

interface bus_held;
  bit [3:0] data = 4'b0010;
  function int ix(int n);
    if (n != 0) ix = n;
  endfunction
  modport rd(input .pick(data[ix(0)]));
endinterface

module sink_print(bus_print.rd p);
  bit b;
  initial begin
    #1 b = p.pick;
    $display("%b", b);
    #2 b = p.pick;
    $display("%b", b);
  end
endmodule

module sink_held(bus_held.rd p, output bit y);
  bit a, b;
  assign y = p.pick;
  initial begin
    #2 a = p.pick;
    #2 b = p.pick;
    $display("held %b %b y=%b", a, b, y);
  end
endmodule

module top;
  bus_print ip();
  bus_held ih();
  wire y;
  sink_print up(ip);
  sink_held uh(ih, y);
  initial begin
    #1 void'(ih.ix(1));
    #1 ip.data = 4'b0001;
    #1 ih.data = 4'b0001;
    #2 ih.data = 4'b0010;
    #1 $display("cont %b", y);
  end
  // CHECK: M1
  // CHECK-NEXT: M0
  // CHECK-NEXT: held 1 0 y=0
  // CHECK-NEXT: cont 1
endmodule
