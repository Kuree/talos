// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/converge-limit-callback.c -I%resource_dir/include -o %t.so
// RUN: talos --vpi=full -O3 %s %t.so -o %t.exe
// RUN: not %t.exe --converge-limit=100 +synch 2>&1 | FileCheck %s --check-prefix=SYNCH
// RUN: not %t.exe --converge-limit=100 +end 2>&1 | FileCheck %s --check-prefix=END
// RUN: not %t.exe --converge-limit=100 +change 2>&1 | FileCheck %s --check-prefix=CHANGE
// RUN: not %t.exe --converge-limit=2000 +four 2>&1 | FileCheck %s --check-prefix=FOUR

// Callbacks also hold a time slot (IEEE 1800-2023 4.5): one that registers
// itself again for the current time (38.36.2), and a cbValueChange callback that
// writes its own variable (38.36.1), which runs again without a step of the
// scheduler. The error names the reason, since no process runs. Each callback
// counts, also where several run in one step: four that run 1000 times each.

// SYNCH: error: the design did not converge at time 0: a process ran 100 times without time advancing
// SYNCH-NEXT: still running: cbReadWriteSynch callbacks
// SYNCH-NOT: end
// END: error: the design did not converge at time 0: a process ran 100 times without time advancing
// END-NEXT: still running: cbAtEndOfSimTime callbacks
// CHANGE: error: the design did not converge at time 1: a process ran 100 times without time advancing
// CHANGE-NEXT: still running: cbValueChange callbacks
// CHANGE-NOT: end
// FOUR: error: the design did not converge at time 0: a process ran 2000 times without time advancing
// FOUR-NEXT: still running: cbReadWriteSynch callbacks
// FOUR-NOT: end
module top;
  bit q;
  initial begin
    #1 q = 1;
    #5 $display("end");
    $finish(0);
  end
endmodule
