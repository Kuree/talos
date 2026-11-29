// RUN: talos -O3 --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 24.7: $exit terminates every initial procedure of its
// program and their descendants, the thread that calls it included, also
// when it calls $exit inside a function that a virtual method of a task
// calls: nothing after the $exit runs in any thread of the program. Final
// procedures still run when the simulation ends (9.2.3).
module top;
  final $display("final top");
  tb tb_i();
endmodule

program tb;
  class Base;
    virtual function void go(input int a);
    endfunction
  endclass
  class Quitter extends Base;
    virtual function void go(input int a);
      quit(a);
    endfunction
  endclass
  int trace = 0;
  function automatic void quit(input int a);
    trace = trace * 10 + 1;
    if (a == 2) $exit;
    trace = trace * 10 + 2;
  endfunction
  task automatic t(input int a);
    Base dispatch;
    Quitter quitter = new;
    dispatch = quitter;
    dispatch.go(a);
    trace = trace * 10 + 3;
  endtask
  final $display("tb final trace=%0d", trace);
  initial begin
    t(1);
    t(2);
    trace = trace * 10 + 7;
    $display("not reached trace=%0d", trace);
  end
  initial begin
    #5 $display("other program thread trace=%0d", trace);
  end
endprogram

// CHECK-NOT: not reached
// CHECK-NOT: other program thread
// CHECK-DAG: final top
// CHECK-DAG: tb final trace=1231
