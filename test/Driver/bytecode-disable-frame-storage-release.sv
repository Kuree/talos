// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t.exe
// RUN: env TALOS_RT_GC_THRESHOLD=1 TALOS_RT_GC_DIAGNOSTICS=1 %t.exe 2>&1 | FileCheck %s

// IEEE 1800-2023 9.6.2, 6.21: a disable that ends a task, or a named block of
// a task that called others, ends those calls and their automatic variables.
// A bytecode task call runs in its caller's frame stack; the frames a disable
// discards release their automatic storage, so an object referenced only from
// it can be collected, as it can in native code where each call is its own
// activation.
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
  event go;

  // Disabled by name from another process while it waits.
  task automatic waits(int i);
    holder_t a;
    a.h = new(i);
    -> go;
    #10;
    sink += a.h.v;
  endtask

  // A call inside a named block of its caller, which another process
  // disables while the call waits.
  task automatic inner_waits(int i);
    holder_t a;
    a.h = new(i);
    -> go;
    #10;
    sink += a.h.v;
  endtask
  task automatic remote(int i);
    begin : blk
      inner_waits(i);
      sink += 1;
    end
  endtask

  // A call that disables a named block of its caller's caller, discarding
  // the frame between.
  task automatic leaf(int i);
    disable local_.blk;
  endtask
  task automatic middle(int i);
    holder_t a;
    a.h = new(i);
    leaf(i);
    sink += a.h.v;
  endtask
  task automatic local_(int i);
    begin : blk
      middle(i);
      sink += 1;
    end
  endtask

  int mode;
  initial begin
    for (int i = 0; i < 100; i++) begin
      mode = 0;
      waits(i);
      #1;
      mode = 1;
      remote(i);
      #1;
      local_(i);
    end
    $display("sink=%0d", sink);
  end
  always @go begin
    #1;
    if (mode == 0)
      disable waits;
    else
      disable remote.blk;
  end
endmodule

// CHECK: sink=0
// CHECK: talos-gc-diagnostics {{.*}} allocated_objects=300 reclaimed_objects={{29[0-9]|300}} polled=1
