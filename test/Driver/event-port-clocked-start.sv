// RUN: talos -O3 --top=top %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O3 --top=indexed %s -o %t.exe
// RUN: %t.exe | FileCheck %s --check-prefix=INDEX
// RUN: talos -O0 --top=object %s -o %t.exe
// RUN: %t.exe | FileCheck %s --check-prefix=OBJECT
// RUN: talos -O3 --top=assigned %s -o %t.exe
// RUN: %t.exe | FileCheck %s --check-prefix=ASSIGN

module sub(input event b, input var event slice[2], input bit clk);
  int h, n, hits;
  always @(b) h++;
  initial forever @(slice[0]) hits++;
  always_ff @(posedge clk) n <= n + 1;
endmodule

module top;
  bit clk;
  event e[3];
  sub s(e[1], e[1:2], clk);
  always #5 clk = ~clk;
  initial begin
    repeat (3) #10 ->e[1];
    #1 $display("h=%0d n=%0d", s.h, s.n); // CHECK: h=3 n=3
    $display("slice=%0d", s.hits); // CHECK-NEXT: slice=3
    $finish(0);
  end
endmodule

typedef struct { event ev; } packet;

module waiter(input var packet b, input var bit clk);
  int h, n;
  initial @(b.ev) h = int'($time);
  always_ff @(posedge clk) n <= n + 1;
endmodule

// The wait captures p[1].ev. A later port update cannot redirect a wait
// that already captured p[0].ev (IEEE 1800-2023 15.5.5.1).
module indexed;
  bit clk;
  packet p[2];
  int i = 0, ix;
  assign ix = i + 1;
  waiter s(p[ix], clk);
  always #5 clk = ~clk;
  initial begin
    #10 ->p[0].ev;
    #10 ->p[1].ev;
    #1 $display("h=%0d n=%0d", s.h, s.n); // INDEX: h=20 n=2
    $finish(0);
  end
endmodule

class cell_t;
  event fired;
endclass

module object_waiter(input var cell_t a, input var bit clk);
  int h, n;
  initial @(a.fired) h = int'($time);
  always_ff @(posedge clk) n <= n + 1;
endmodule

// The port carries a handle. The wait captures the event of its object.
module object;
  bit clk, raw, sel;
  cell_t c = new, d = new;
  assign sel = raw ^ 1;
  object_waiter s(sel ? c : d, clk);
  always #5 clk = ~clk;
  initial begin
    #10 ->d.fired;
    #10 ->c.fired;
    #1 $display("h=%0d n=%0d", s.h, s.n); // OBJECT: h=20 n=2
    $finish(0);
  end
endmodule

// Sorting the chain must leave the event copy before both waits, even with
// an always_comb after it (IEEE 1800-2023 4.7, 4.9.1, 15.5.5.1).
module assigned;
  bit clk;
  int h, n;
  int dst;
  wire [7:0] result;
  assign result = dst + 1;
  assign result = dst + 1;
  event z[2], q;
  assign q = z[1];
  initial @(q) h = int'($time);
  int hits;
  always @(q) hits++;
  always_comb dst = n + 2;
  always #5 clk = ~clk;
  always_ff @(posedge clk) n <= n + 1;
  initial begin
    #10 ->z[0];
    #10 ->z[1];
    #1 $display("h=%0d n=%0d", h, n); // ASSIGN: h=20 n=2
    $display("result=%0d", result); // ASSIGN-NEXT: result=5
    $display("hits=%0d", hits); // ASSIGN-NEXT: hits=1
    $finish(0);
  end
endmodule
