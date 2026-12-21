// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.17: the statement after expect runs after the Observed
// region in which the property completes, so a module process goes on in
// Active, before any program code (4.5). Action block code runs in Reactive
// (4.4.2.6), and the module process returns to Active after it.
module top;
  bit clk, after;
  bit x[6], y[6];
  time program_time = 1;
  event start;
  tb t();

  always #5 clk = ~clk;
  for (genvar i = 0; i < 6; i++) begin : g
    always @(x[i]) y[i] = 1;
  end

  // A #0 lets the always block above run only if this is the active region set.
  task automatic look(string name, int i);
    after = program_time == $time;
    x[i] = 1;
    #0 $display("%s: %s program, %s", name, after ? "after" : "before",
                y[i] ? "Active" : "Reactive");
  endtask
  task automatic expects(string name, int i);
    expect (@(posedge clk) 1);
    look(name, i);
  endtask

  initial begin
    // CHECK: no action: before program, Active
    expect (@(posedge clk) 1);
    look("no action", 0);
    // CHECK-NEXT: unused else: before program, Active
    expect (@(posedge clk) 1) else $display("BAD");
    look("unused else", 1);
    // CHECK-NEXT: pass action
    // CHECK-NEXT: after pass action: after program, Active
    expect (@(posedge clk) 1) $display("pass action");
    look("after pass action", 2);
    // CHECK-NEXT: fail action
    // CHECK-NEXT: after fail action: after program, Active
    expect (@(posedge clk) 0) else $display("fail action");
    look("after fail action", 3);
    // CHECK-NEXT: task of a module: before program, Active
    expects("task of a module", 4);
    #1 -> start;
  end
endmodule

program tb;
  initial forever begin
    @(posedge top.clk);
    top.program_time = $time;
  end
  // CHECK-NEXT: task of a program: after program, Reactive
  initial begin
    @(top.start);
    top.expects("task of a program", 5);
    $finish;
  end
endprogram
