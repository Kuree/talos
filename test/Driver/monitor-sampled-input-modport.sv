// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

interface Bus;
  int words[2] = '{7, 8};
  int q[$] = '{1, 2};
  logic [129:0] bits = '0;
  struct { int n; } record = '{3};
  modport rd(input words, q, bits, record);
endinterface

module top;
  Bus bus();
  virtual Bus.rd v = bus;
  bit index;
  initial begin
    #1 $monitor("%0d %0d %0d %b %0d", $time, $sampled(v.words[index]),
                $sampled(v.q[index]), $sampled(v.bits[129]),
                $sampled(v.record.n));
    #1 index = 1;
    #1 bus.words[1] = 9;
    bus.q[1] = 4;
    bus.bits[129] = 1;
    bus.record.n = 5;
    #1;
    #1 $finish(0);
  end
endmodule

// CHECK:      1 7 1 0 3
// CHECK-NEXT: 3 8 2 0 3
// CHECK-NEXT: 4 9 4 1 5
// CHECK-NOT:  {{.}}
