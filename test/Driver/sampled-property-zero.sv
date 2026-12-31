// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A real tick at zero and a missing tick both use the default of
// the property type (16.5.1). The positive tick sees the initializer.
class C;
  int x = 3;
endclass
module top;
  C h = new;
  bit c;
  function automatic int get(); return h.x; endfunction
  always @(posedge c)
    $display("%0d", $past(get()));
  initial begin
    #0 c = 1;
    repeat (2) begin
      #1 c = 0;
      #1 h.x += 2; c = 1;
    end
  end
endmodule

// CHECK: 0
// CHECK-NEXT: 0
// CHECK-NEXT: 3
