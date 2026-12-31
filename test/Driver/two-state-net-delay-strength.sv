// RUN: talos -O3 --two-state %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// With two states too, a net takes the strength of its drivers with their
// value, after its delay (IEEE 1800-2023 21.2.1.4, 28.16).
module top;
  logic v = 1;
  wire #5 one, two;
  assign (pull0, strong1) one = v;
  assign (weak0, strong1) two = v;
  assign (pull0, pull1) two = v;

  initial begin
    #4 $display("%v%b %v%b", one, one, two, two);
    #4 $display("%v%b %v%b", one, one, two, two);
    v = 0;
    #4 $display("%v%b %v%b", one, one, two, two);
    #4 $display("%v%b %v%b", one, one, two, two);
  end
endmodule

// CHECK:      Pu00 Pu00
// CHECK-NEXT: St11 St11
// CHECK-NEXT: St11 St11
// CHECK-NEXT: Pu00 Pu00
