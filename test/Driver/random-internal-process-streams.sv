// RUN: talos -O0 %s -o %t.o0 && %t.o0 > %t.o0.log
// RUN: talos -O3 %s -o %t.o3 && %t.o3 > %t.o3.log
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc > %t.bc.log
// RUN: cmp %t.o0.log %t.o3.log
// RUN: cmp %t.o3.log %t.bc.log
// RUN: FileCheck %s --input-file=%t.o3.log

// IEEE 1800-2023 18.14.1, 18.14.2: the process that runs a pending report, a
// delayed assignment or an action block draws from a generator of its own. It
// is another one for each activation, also of the same statement, and the same
// one in each run and in each tier. The process that has the statement keeps
// its generator.

module top;
  bit clk;
  int unsigned values[$], n1, n2;
  string states[$];
  bit never;

  always #5 clk = !clk;

  function automatic void draw();
    states.push_back(process::self().get_randstate());
    values.push_back($urandom);
  endfunction

  function automatic void drew(string name, int count);
    bit distinct = 1;
    foreach (values[i])
      for (int j = 0; j < i; j++)
        distinct &= values[i] != values[j] && states[i] != states[j];
    $display("%s %b %b", name, values.size() == count, distinct);
    foreach (values[i]) $display("  %h", values[i]);
  endfunction

  a1: assert property (@(posedge clk) never) else draw();
  a2: assert property (@(posedge clk) never) else draw();

  initial begin
    automatic process self = process::self();
    string state;
    self.srandom(7);
    state = self.get_randstate();
    repeat (2) begin
      assert #0 (never) else draw();
      assert #0 (never) else draw();
      assert final (never) else $display("final %h", $urandom);
      #1;
    end
    // CHECK: reports 1 1
    drew("reports", 4);
    // Reports after the same seed still differ from the earlier ones.
    self.srandom(7);
    assert #0 (never) else draw();
    // CHECK: kept 1
    $display("kept %b", self.get_randstate() == state);
    #1;
    // CHECK: seeded 1 1
    drew("seeded", 5);
    #18;
    // CHECK: actions 1 1
    drew("actions", 9);
    $finish;
  end
endmodule
