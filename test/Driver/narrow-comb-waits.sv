// RUN: talos -O3 --mlir-timing --top=t %s -o %t 2>&1 | FileCheck %s --check-prefix=NARROW
// RUN: %t | FileCheck %s
// RUN: talos -O0 --top=t %s -o %t.O0
// RUN: %t.O0 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --top=t %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: a combinational procedure waits for all that its
// text reads. Both processes here can leave out what the parameter turns off.
// NARROW: talos continuous sensitivity: refined={{[0-9]+}} narrowed=2
module t #(parameter bit ON = 0);
  typedef struct packed {logic [7:0] hi; logic [7:0] lo;} pair_t;
  logic a = 0, c = 0;
  pair_t s = 16'h1234;
  logic [7:0] x, y;

  always_comb begin : comb
    x = 0;
    if (ON) x = {8{c}};
    else if (a) x = s.lo;
  end
  always_latch begin : latch
    if (ON) y = s.hi;
    if (a) y = s.lo;
  end

  initial begin
    // CHECK: 1: 00 xx
    #1 $display("%0t: %h %h", $time, x, y);
    a = 1;
    // CHECK-NEXT: 2: 34 34
    #1 $display("%0t: %h %h", $time, x, y);
    s.hi = 8'hff;
    // CHECK-NEXT: 3: 34 34
    #1 $display("%0t: %h %h", $time, x, y);
    s.lo = 8'h56;
    // CHECK-NEXT: 4: 56 56
    #1 $display("%0t: %h %h", $time, x, y);
    c = 1;
    // CHECK-NEXT: 5: 56 56
    #1 $display("%0t: %h %h", $time, x, y);
    a = 0;
    // CHECK-NEXT: 6: 00 56
    #1 $display("%0t: %h %h", $time, x, y);
  end
endmodule
