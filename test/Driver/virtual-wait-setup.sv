// RUN: talos -O3 --compile-threads=1 --vpi=off --dump-ir-before=talos-sim-mark-bounded-loops --dump-ir-path=%t.mlir %s -o %t
// RUN: FileCheck %s --check-prefix=IR < %t.mlir
// RUN: talos -O3 --vpi=off --debug-check-wakeups %s -o %t
// RUN: %t | FileCheck %s
// RUN: not --status=19 %t +null 2>&1 | FileCheck %s --check-prefix=NULL

// A synchronous ref write to a nested field ends before the wait (13.5.2).
// The gate changes after the first edge and drops in the NBA region of the
// second. Only the second edge sees it (9.4.2.3).
// IR-COUNT-2: simulation.suspend.edge_iff posedge
// IR-NOT: simulation.suspend.observe
// CHECK: accepted 15
// NULL: virtual interface member access used a null or invalid handle.
interface Bus;
  bit clk, en;
endinterface

module top;
  Bus a(), b();
  class Config;
    virtual Bus link;
  endclass
  class Agent;
    Config cfg;
    task run();
      @(posedge cfg.link.clk iff cfg.link.en);
      $display("accepted %0t", $time);
    endtask
  endclass
  function automatic void install(ref virtual Bus link);
    link = b;
  endfunction
  Agent agent = new;
  initial begin
    agent.cfg = new;
    if (!$test$plusargs("null")) install(agent.cfg.link);
    agent.run();
  end
  initial begin
    a.en = 1;
    #3 a.clk = 1;
    #2 b.clk = 1;
    #1 b.en = 1;
    #4 b.clk = 0;
    #5 b.clk = 1;
    b.en <= 0;
    #1 $finish;
  end
endmodule
