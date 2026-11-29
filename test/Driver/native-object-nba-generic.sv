// RUN: talos -O3 --vpi=off --native-scheduler=generic %s -o %t.exe
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t.exe | FileCheck %s

// IEEE 1800-2023 4.9.4, 7.5, 7.10, 10.4.2: under the generic native scheduler
// the generated code reads its own state image, not the runtime's canonical
// plane. An NBA of a queue, a dynamic array or a class handle commits its
// object into that image too, and the object stays reachable while the NBA
// is queued even when another process makes the collector run first.
module native_object_nba_generic;
  class C;
    int x;
    function new(int y);
      x = y;
    endfunction
  endclass
  logic clk = 0;
  int cycles = 0, total = 0;
  int q[$];
  int d[];
  C c;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    automatic int next[] = new[d.size() + 1](d);
    next[d.size()] = cycles * 2;
    q <= {q, cycles};
    d <= next;
    c <= new(cycles);
  end
  always @(posedge clk) begin
    automatic string acc = "";
    for (int i = 0; i < 20; i++) acc = {acc, "zzzzzzzzzzzzzzzz"};
    total += acc.len();
    cycles <= cycles + 1;
    if (cycles == 4) begin
      $display("q=%p d=%p c=%0d", q, d, c.x);
      $finish;
    end
  end
endmodule

// CHECK: q='{0, 1, 2, 3} d='{0, 2, 4, 6} c=3
