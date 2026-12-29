// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --vpi=full %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 27.5, 25.9. An inactive arm may be the first use
// of a virtual interface type that a later instance needs.
// CHECK: 4 21
interface bus #(int W);
  bit [W-1:0] data;
endinterface

module client #(bit wide);
  int value;
  if (wide) begin : access
    bus #(5) i();
    virtual bus #(5) v = i;
    always_comb value = v.data;
  end else begin : access
    bus #(3) i();
    virtual bus #(3) v = i;
    always_comb value = v.data;
  end
endmodule

module top;
  client #(0) a();
  client #(1) b();
  initial begin
    a.access.v.data = 4;
    b.access.v.data = 21;
    #1 $display("%0d %0d", a.value, b.value);
  end
endmodule
