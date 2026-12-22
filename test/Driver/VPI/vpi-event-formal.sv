// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --vpi=full --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --vpi=full --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A task or function may have an event as a formal under --vpi=full. An event
// is no variable, so vpiExpr of its io decl has nothing to return, unless it is
// passed by reference (IEEE 1800-2023 37.13).
module top;
  event single, pair[2];
  task automatic by_value(event e, int tag, ref event r);
    @(e) $display("value %0d", tag);
  endtask
  task automatic by_array(event e[2]);
    @(e[1]) $display("array");
  endtask
  task kept(event e);
    @(e) $display("static");
  endtask
  function automatic void fire(event e);
    ->e;
  endfunction
  initial begin
    fork
      by_value(single, 1, single);
      by_array(pair);
      kept(single);
    join_none
    #1 fire(single);
    ->pair[1];
    // CHECK-DAG: value 1
    // CHECK-DAG: array
    // CHECK-DAG: static
    #1;
    // CHECK: end
    $display("end");
  end
endmodule
