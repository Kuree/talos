// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// An event control waits for a change of the value of its expression, which may
// be a string: a class property, a method or function result, an element of a
// queue, or a member that a virtual interface selects (IEEE 1800-2023 9.4.2,
// 25.9).

interface ifc;
  string name;
endinterface

module top;
  class C;
    string s;
    string pair[2];
    function string quoted();
      return {"<", s, ">"};
    endfunction
  endclass

  C c = new, d = new;
  ifc i0 (), i1 ();
  virtual ifc v = i0;
  string plain, queue[$];
  bit clk;
  int runs[8], either;

  function string result();
    return plain;
  endfunction

  always @(c.s) runs[0]++;
  always @(c.quoted()) runs[1]++;
  always @(c.pair[1]) runs[2]++;
  always @(result()) runs[3]++;
  always @(queue[0]) runs[4]++;
  always @(v.name) runs[5]++;
  always @(c.s or posedge clk) runs[6]++;
  always @(plain or c.quoted()) runs[7]++;
  always @(c.pair[0] or c.pair[1]) either++;

  task show(string change);
    #1 $write("%s:", change);
    foreach (runs[i])
      $write(" %0d", runs[i]);
    $display;
  endtask

  initial begin
    // CHECK: start: 0 0 0 0 0 0 0 0
    show("start");
    // CHECK-NEXT: c.s: 1 1 0 0 0 0 1 1
    c.s = "a"; show("c.s");
    // CHECK-NEXT: same c.s: 1 1 0 0 0 0 1 1
    c.s = "a"; show("same c.s");
    // CHECK-NEXT: pair[0]: 1 1 0 0 0 0 1 1
    c.pair[0] = "a"; show("pair[0]");
    // CHECK-NEXT: pair[1]: 1 1 1 0 0 0 1 1
    c.pair[1] = "a"; show("pair[1]");
    // CHECK-NEXT: plain: 1 1 1 1 0 0 1 2
    plain = "a"; show("plain");
    // CHECK-NEXT: push_back: 1 1 1 1 1 0 1 2
    queue.push_back("a"); show("push_back");
    // CHECK-NEXT: queue[0]: 1 1 1 1 2 0 1 2
    queue[0] = "b"; show("queue[0]");
    // CHECK-NEXT: clk: 1 1 1 1 2 0 2 2
    clk = 1; show("clk");
    // CHECK-NEXT: i1.name: 1 1 1 1 2 0 2 2
    i1.name = "a"; show("i1.name");
    // CHECK-NEXT: v: 1 1 1 1 2 1 2 2
    v = i1; show("v");
    // CHECK-NEXT: equal object: 1 1 1 1 2 1 2 2
    d.s = "a"; d.pair[1] = "a"; c = d; show("equal object");
    // CHECK-NEXT: d.s: 2 2 1 1 2 1 3 3
    d.s = "b"; show("d.s");
    // CHECK-NEXT: empty: 3 3 1 1 2 1 4 4
    d.s = ""; show("empty");
    // CHECK-NEXT: either: 5
    #1 d.pair[0] = "c";
    #1 d.pair[0] = "";
    #1 $display("either: %0d", either);
    $finish(0);
  end
endmodule
