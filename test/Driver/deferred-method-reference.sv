// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --vpi=full %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.4. The receiver and input are values, while the
// first explicit argument aliases the same variable until the call.
module top;
  int x = 7;
  class C;
    function void show(const ref int live, input int value);
      $display("method %0d %0d", live, value);
    endfunction
  endclass
  C c = new;
  task automatic show(input int value);
    $display("task %0d", value);
  endtask
  int q;
  task report(input int value);
    $display("static_task %0d", value);
  endtask
  function automatic int f();
    assert #0 (0) else $display("obs %0d", q);
    return 1;
  endfunction

  initial begin
    assert #0 (1) c.show(x, x);
    assert final (1) show(7);
    x = 9;
    c = null;
    #1 assert final (0) else report(q);
    q <= f();
    report(99);
    #1 $display("kept %0d %0d", q, report.value);
  end
endmodule

// CHECK: method 9 7
// CHECK-NEXT: task 7
// CHECK-NEXT: static_task 99
// CHECK-NEXT: obs 0
// CHECK-NEXT: static_task 0
// CHECK-NEXT: kept 1 99
