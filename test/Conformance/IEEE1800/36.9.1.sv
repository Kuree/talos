// CLAUSE: vlog_startup_routines registers a task and a function that the source can then call
// XFAIL: *
// User-defined system functions are not supported yet; only an unknown system task called as a statement binds to a VPI registration.
// RUN: %clang -shared -fPIC %S/Inputs/36.9.1/probe.c -I%resource_dir/include -o %t.vpi.so
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --vpi=full -O3 --execution-tier=%tier %s %t.vpi.so -o %t.exe
// RUN: %t.exe
// CHECK: registered task=1 function=1
// CHECK: hello from task
// CHECK: answer=42

module top;
  int got;
  initial begin
    $hello;
    got = $answer();
    $display("answer=%0d", got);
    $finish;
  end
endmodule
