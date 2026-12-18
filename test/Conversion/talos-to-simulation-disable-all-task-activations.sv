// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.6.2: disabling a block inside an automatic task disables
// it in all concurrent executions of the task, also by its simple name and
// from a fork child. In a function only the innermost activation is meant:
// disabling a block that called the function is undefined.

module top;
  task automatic block_task(int delay, bit stop);
    begin : body
      #delay;
      if (stop)
        disable body;
    end
  endtask

  task automatic guarded_task(int delay);
    fork : guard
      begin
        #delay;
        disable guard;
      end
      #20;
    join
  endtask

  function automatic int block_function(int depth);
    begin : body
      if (depth > 0)
        void'(block_function(depth - 1));
      else
        disable body;
    end
    return depth;
  endfunction

  initial begin
    fork
      block_task(1, 1);
      block_task(2, 0);
      guarded_task(3);
      guarded_task(5);
    join
    void'(block_function(2));
  end
endmodule

// CHECK-LABEL: name = "top.block_task"
// CHECK: simulation.control.enter [[BODY_ID:[0-9]+]]
// CHECK: %[[SELECTED:.*]] = simulation.control.disable_selected [[BODY_ID]] <{hierarchical = true}>
// CHECK-NEXT: simulation.control.match %[[SELECTED]],

// CHECK-LABEL: name = "top.guarded_task.$fork
// CHECK: simulation.control.disable [[GUARD_ID:[0-9]+]] <{hierarchical = true}>

// CHECK-LABEL: name = "top.block_function"
// CHECK: %[[FUNCTION_BODY:.*]] = simulation.control.enter [[FUNCTION_BODY_ID:[0-9]+]]
// CHECK: simulation.control.disable [[FUNCTION_BODY_ID]] activation %[[FUNCTION_BODY]]
