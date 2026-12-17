// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t.exe
// RUN: env TALOS_RT_GC_THRESHOLD=1 TALOS_RT_GC_DIAGNOSTICS=1 %t.exe 2>&1 | FileCheck %s

// IEEE 1800-2023 6.21, 8.29: automatic variables last only as long as their
// call. A bytecode frame releases its automatic storage after the storage's
// last use, so an object referenced only from an ended call's automatic
// struct can be collected, as it can in native code.
module top;
  class C;
    int v;
    function new(int x);
      v = x;
    endfunction
  endclass

  typedef struct {
    C h;
    int n;
  } holder_t;

  int sink;

  task automatic hold(int i);
    holder_t a;
    a.h = new(i);
    sink += a.h.v;
  endtask

  initial begin
    for (int i = 0; i < 200; i++)
      hold(i);
    $display("sink=%0d", sink);
  end
endmodule

// CHECK: sink=19900
// CHECK: talos-gc-diagnostics {{.*}} allocated_objects=200 reclaimed_objects={{1[0-9][0-9]|200}} polled=1
