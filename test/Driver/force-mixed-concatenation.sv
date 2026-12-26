// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 6.11.2, 10.6: the targets of a force or an assign in a
// concatenation may have two and four states. An x becomes 0 in the former.

module top;
  bit two; logic four; bit [3:0] twos; logic [3:0] fours;
  logic [4:0] source = 5'b1x0x1;
  initial begin
    #1 force {two, four} = 2'b10;
    #1 $display("%b %b", two, four);
    force {two, four} = 2'bxx;
    #1 $display("%b %b", two, four);
    release {two, four};
    assign {twos, fours} = {source[3:0], source[4:1]};
    #1 $display("%b %b", twos, fours);
    source = 5'b01xz0;
    #1 $display("%b %b", twos, fours);
    deassign {twos, fours};
    source = 0;
    #1 $display("%b %b", twos, fours);
  end
endmodule

// CHECK: 1 0
// CHECK-NEXT: 0 x
// CHECK-NEXT: 0001 1x0x
// CHECK-NEXT: 1000 01xz
// CHECK-NEXT: 1000 01xz
