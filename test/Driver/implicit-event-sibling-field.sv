// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// 9.4.2.2, 13.5.2. Reading the tag includes the contents of the
// sibling queue even when no queue expression occurs in the statement.
module top;
  struct { int tag; int q[$]; } s;
  task automatic edit(ref int row[$]);
    row[0]++;
  endtask
  initial #0 forever @* $display("at %0d tag %0d", $time, s.tag);
  initial begin
    s.q = {0};
    #1 edit(s.q);
    #1 s.tag = 5;
    #1 $finish;
  end
endmodule
// CHECK: at 1 tag 0
// CHECK-NEXT: at 2 tag 5
