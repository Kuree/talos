// RUN: talos -O3 --vpi=off %s -o %t.exe
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t.exe | FileCheck %s

// IEEE 1800-2023 4.9.4, 7.8, 7.10, 8.29, 10.4.2: one process stages NBAs of
// a queue, an associative array and a class handle, each a new object, while
// another process of the same slot allocates enough for the collector to run
// before the NBA region. Each staged object must stay reachable until its
// commit.
module native_object_nba_gc;
  class C;
    int x;
    function new(int y);
      x = y;
    endfunction
  endclass
  logic clk = 0;
  int cycles = 0, total = 0;
  int q[$];
  int a[int];
  C c;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    automatic int next[int] = a;
    next[cycles] = cycles * 3;
    q <= {q, cycles};
    a <= next;
    c <= new(cycles);
  end
  always @(posedge clk) begin
    automatic string acc = "";
    for (int i = 0; i < 20; i++) acc = {acc, "zzzzzzzzzzzzzzzz"};
    total += acc.len();
    cycles <= cycles + 1;
    if (cycles == 8) begin
      $display("q=%p a=%p c=%0d", q, a, c.x);
      $finish;
    end
  end
endmodule

// CHECK: q='{0, 1, 2, 3, 4, 5, 6, 7} a='{0:0, 1:3, 2:6, 3:9, 4:12, 5:15, 6:18, 7:21, 8:24} c=7
