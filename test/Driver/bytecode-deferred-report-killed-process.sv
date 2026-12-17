// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.4.2, 16.4.4: only a resumption from an event control or
// wait, a rerun of an always_comb or always_latch procedure and a disable of
// the outermost scope flush a process's pending deferred assertion reports.
// Reports of a process that ends in between still mature: one that a disable
// of a task or an inner block ends, a killed one (9.7) and one that a disable
// fork ends (9.6.3).
module top;
  int x = 0;
  process killed;

  task automatic by_task();
    fork
      begin
        #1;
        assert #0 (x) else $display("task-disable");
        #5;
      end
    join_none
    #5;
  endtask
  initial by_task();
  initial begin
    begin : inner
      fork
        begin
          #1;
          assert #0 (x) else $display("inner-disable");
          #5;
        end
      join
    end
  end
  initial begin
    fork
      begin
        killed = process::self();
        #1;
        assert #0 (x) else $display("kill");
        #5;
      end
    join
  end
  initial begin
    fork
      begin
        #1;
        assert #0 (x) else $display("disable-fork");
        #5;
      end
    join_none
    #1;
    #0;
    #0 disable fork;
  end
  // The child ends with the outermost scope of its procedure.
  initial begin : outermost
    fork
      begin
        #1;
        assert #0 (x) else $display("BAD outermost-disable");
        #5;
      end
    join
  end
  initial begin
    #1;
    #0;
    #0 disable by_task;
    disable inner;
    disable outermost;
    killed.kill();
  end
endmodule

// CHECK-NOT: BAD
// CHECK-DAG: task-disable
// CHECK-DAG: inner-disable
// CHECK-DAG: {{^}}kill
// CHECK-DAG: disable-fork
// CHECK-NOT: BAD
