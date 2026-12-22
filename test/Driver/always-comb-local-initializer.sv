// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// The initializer of an automatic variable runs in the process that declares
// it (IEEE 1800-2023 6.21), so what a function called there reads belongs to
// the sensitivity of always_comb and always_latch (9.2.2.2.1).
interface bus;
  logic [7:0] v = 1;
endinterface
module top;
  logic [7:0] d = 1;
  logic [7:0] direct, nested, loop, latched, member;
  bus b();
  virtual bus vb = b;
  function automatic logic [7:0] get(); return d; endfunction
  function automatic logic [7:0] getMember(); return vb.v; endfunction
  always_comb begin
    automatic logic [7:0] t = get();
    direct = t;
  end
  always_comb if (1) begin
    automatic logic [7:0] t = get();
    nested = t;
  end
  always_comb begin
    loop = 0;
    for (int i = get(); i < 10; i++) loop++;
  end
  always_latch begin
    automatic logic [7:0] t = get();
    if (t != 0) latched = t;
  end
  always_comb begin
    automatic logic [7:0] t = getMember();
    member = t;
  end
  initial begin
    // CHECK: 1 1 9 1 1
    #1 $display("%0d %0d %0d %0d %0d", direct, nested, loop, latched, member);
    d = 7;
    b.v = 8;
    // CHECK-NEXT: 7 7 3 7 8
    #1 $display("%0d %0d %0d %0d %0d", direct, nested, loop, latched, member);
    $finish(0);
  end
endmodule
