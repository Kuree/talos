// RUN: talos -O2 %s -o %t && %t | FileCheck %s --implicit-check-not=discarded

// IEEE 1800-2023 16.4.2, 16.14.6.2: a process that has been suspended in a wait
// statement reaches a flush point when it resumes. A change that leaves the
// condition false does not resume it (9.4.3), so its pending reports are made,
// and neither does a condition that is true at once. The queue of the process
// also has the reports of the subroutines it calls.

module top;
  logic clk = 0, a = 0, b = 0, t = 0;
  logic [1:0] v = 0;

  function void check(string name);
    assert #0 (t) else $display("%0t %s", $time, name);
  endfunction
  task waitBoth;
    wait (a && b);
  endtask

  initial #1 begin
    assert #0 (t) else $display("%0t observed kept", $time);
    wait (a && b) $display("%0t both", $time);
  end
  initial #1 begin
    assert final (t) else $display("%0t final kept", $time);
    wait (v == 3) $display("%0t three", $time);
  end
  initial #1 begin
    assert property (@(posedge clk) t) else $display("%0t property kept", $time);
    wait (a && b);
  end
  initial #1 begin
    check("function kept");
    wait (a && b);
  end
  initial #1 begin
    check("task kept");
    waitBoth;
  end
  initial #1 begin
    check("not suspended kept");
    wait (!t);
    assert #0 (t) else $display("%0t not suspended, own kept", $time);
    wait (!t);
  end

  initial #1 begin
    assert #0 (t) else $display("%0t observed discarded", $time);
    wait (a);
  end
  initial #1 begin
    assert final (t) else $display("%0t final discarded", $time);
    wait (v == 1);
  end
  initial #1 begin
    assert property (@(posedge clk) t)
    else $display("%0t property discarded", $time);
    wait (a && !b);
  end
  initial #1 begin
    check("function discarded");
    wait (a || b);
  end

  initial begin
    #1 #0 #0 a = 1; v = 1;
    #1 clk = 1;
    #1 b = 1; v = 3;
  end
endmodule

// CHECK-DAG: 1 observed kept
// CHECK-DAG: 1 final kept
// CHECK-DAG: 1 function kept
// CHECK-DAG: 1 task kept
// CHECK-DAG: 1 not suspended kept
// CHECK-DAG: 1 not suspended, own kept
// CHECK: 2 property kept
// CHECK-DAG: 3 both
// CHECK-DAG: 3 three
