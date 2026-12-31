// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

module top;
  bit c, go = 1;
  string s = "A";
  always @(posedge c)
    $display("%s %b %b", $past($past(s,1,go)), $changed(s), $stable(s));
  initial begin
    #1 s = "B"; #1 c = 1;
    #1 c = 0; s = "C"; go = 0; #1 c = 1;
    #1 c = 0; s = "D"; go = 1; #1 c = 1;
    #1 c = 0; s = "E"; #1 c = 1;
    #1 c = 0; #1 c = 1;
  end
endmodule

// CHECK: A 1 0
// CHECK-NEXT: A 1 0
// CHECK-NEXT: B 1 0
// CHECK-NEXT: B 1 0
// CHECK-NEXT: D 0 1
