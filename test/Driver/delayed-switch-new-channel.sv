// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The two nets disconnect from the input before they connect to the
// output. Neither held drive has been through that output (28.8, 28.16).
module top;
  bit d, drive = 1, readout;
  wire s, y;
  wire #3 a;
  wire #11 b;
  assign s = d;
  tranif1 (a, s, drive);
  tranif1 (b, s, drive);
  tranif1 (y, a, readout);
  tranif1 (y, b, readout);

  initial begin
    #30 d = 1;
    #5 drive = 0;
    #1 readout = 1;
    #1 $display("%b%b%b", a, b, y);
    #30 $display("%b%b%b", a, b, y);
  end
endmodule
// CHECK: 10x
// CHECK-NEXT: zzz
