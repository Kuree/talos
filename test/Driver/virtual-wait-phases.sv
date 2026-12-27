// RUN: talos -O3 --compile-threads=1 --vpi=off --dump-ir-after=talos-sim-specialize-waits --dump-ir-path=%t.mlir %s -o %t
// RUN: FileCheck %s --check-prefix=IR < %t.mlir
// RUN: talos -O3 --vpi=off --debug-check-wakeups %s -o %t
// RUN: %t | FileCheck %s
// RUN: not --status=19 %t +clear 2>&1 | FileCheck %s --check-prefix=NULL

// The reader runs after both setters return (9.3.2, 13.5). Its peer uses
// another field, installed once by an independent process. The moving
// link must still see a switch to a high clock or diagnose null (25.9).
// IR-COUNT-4: simulation.suspend.edge posedge
// IR: simulation.suspend.observe
// CHECK: peer 2
// CHECK-NEXT: moved 4
// CHECK-NEXT: built 6
// NULL: virtual interface member access used a null or invalid handle.
interface Bus;
  bit c;
endinterface
module top;
  Bus a(), b();
  class Database;
    static function void get(ref virtual Bus dest);
      dest = a;
    endfunction
    static function void copy(inout virtual Bus dest);
      dest = b;
    endfunction
  endclass
  class Agent;
    virtual Bus v, other, moving;
    task build();
      Database::get(v);
      Database::copy(v);
    endtask
    task run();
      @(posedge v.c);
      $display("built %0t", $time);
    endtask
    task watch_peer();
      @(posedge other.c);
      $display("peer %0t", $time);
    endtask
    task watch_move();
      @(posedge moving.c);
      $display("moved %0t", $time);
    endtask
  endclass
  Agent m = new;
  task automatic phases();
    fork m.build(); join
    #1;
    fork m.run(); m.watch_peer(); join
  endtask
  initial phases();
  initial m.other = a;
  initial begin
    m.moving = b;
    m.watch_move();
  end
  initial begin
    #2 a.c = 1;
    #2 if ($test$plusargs("clear")) m.moving = null; else m.moving = a;
    #1 a.c = 0;
    #1 b.c = 1;
    #2 a.c = 1;
    #1 $finish;
  end
endmodule
