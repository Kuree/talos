// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR --implicit-check-not=simulation.observer.reads_begin --implicit-check-not=simulation.observer.reads_discard
// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// The condition always reads the queue named by its variable. Only the
// false path needs the watch. The other call reads just a bit (9.4.3).
// IR: simulation.managed.watch container_size
module top;
  bit ready;
  int q[$] = '{0};
  function automatic bit enabled(); return ready; endfunction
  function automatic int value(); return q[0]; endfunction
  initial begin
    wait (enabled());
    wait (value());
    $display("ready %0d", $time);
    // CHECK: ready 3
  end
  initial begin
    #1 ready = 1;
    #1 q = '{0, 2};
    #1 q[0] = 1;
  end
endmodule
