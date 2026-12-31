// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// More than 16 disjoint slices of one variable exercise the indexed range
// subtraction and linear coalescing path in PrepareWaitNames (9.2.2.2.1).
module top;
  logic [63:0] v = 64'd0;
  bit [20:0] out;
  int runs;

  task automatic set_bit(input int idx, input logic val);
    v[idx] = val;
  endtask

  // NAMES: always_comb {top.v<0+1>, top.v<10+1>, top.v<12+1>, top.v<14+1>, top.v<16+1>, top.v<18+1>, top.v<2+1>, top.v<20+1>, top.v<22+1>, top.v<24+1>, top.v<26+1>, top.v<28+1>, top.v<30+1>, top.v<32+1>, top.v<34+1>, top.v<36+1>, top.v<38+1>, top.v<40+2>, top.v<6+1>, top.v<8+1>}
  always_comb begin
    v[4] = 1'b0;
    out[0] = v[0]; out[1] = v[2]; out[2] = v[4]; out[3] = v[6];
    out[4] = v[8]; out[5] = v[10]; out[6] = v[12]; out[7] = v[14];
    out[8] = v[16]; out[9] = v[18]; out[10] = v[20]; out[11] = v[22];
    out[12] = v[24]; out[13] = v[26]; out[14] = v[28]; out[15] = v[30];
    out[16] = v[32]; out[17] = v[34]; out[18] = v[36]; out[19] = v[38];
    out[20] = v[40] ^ v[41];
    runs = runs + 1;
  end

  initial begin
    #1 $display("r0 %0d %b %b %b", runs, out[0], out[19], out[20]);
    #1 set_bit(4, 1'b1);
    #1 $display("r1 %0d %b %b %b", runs, out[0], out[19], out[20]);
    #1 set_bit(0, 1'b1); set_bit(38, 1'b1); set_bit(41, 1'b1);
    #1 $display("r2 %0d %b %b %b", runs, out[0], out[19], out[20]);
    $finish(0);
  end
endmodule

// CHECK: r0 1 0 0 0
// CHECK-NEXT: r1 1 0 0 0
// CHECK-NEXT: r2 2 1 1 1
