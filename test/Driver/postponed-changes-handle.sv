// RUN: talos -O3 %s -o %t.native
// RUN: not %t.native +MAILBOX 2>&1 | FileCheck %s --check-prefix=MAILBOX
// RUN: not %t.native +SEMAPHORE 2>&1 | FileCheck %s --check-prefix=SEMAPHORE
// RUN: not %t.native +WEAK 2>&1 | FileCheck %s --check-prefix=WEAK
// RUN: not %t.native +PROCESS 2>&1 | FileCheck %s --check-prefix=PROCESS
// RUN: not %t.native +ENTRY 2>&1 | FileCheck %s --check-prefix=ENTRY
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: not %t.bytecode +MAILBOX 2>&1 | FileCheck %s --check-prefix=MAILBOX

// What $strobe calls can reach an object of the design through a handle. The
// change ends the simulation before it is made (IEEE 1800-2023 4.4.2.9).
// MAILBOX-NOT: after
// MAILBOX: error: {{.*}}this changes a mailbox of the design, which is not allowed in the Postponed region
// MAILBOX-NOT: after
// SEMAPHORE-NOT: after
// SEMAPHORE: error: {{.*}}this changes a semaphore of the design, which is not allowed in the Postponed region
// SEMAPHORE-NOT: after
// WEAK-NOT: after
// WEAK: error: {{.*}}this changes a weak reference of the design, which is not allowed in the Postponed region
// WEAK-NOT: after
// PROCESS-NOT: after
// PROCESS: error: {{.*}}this controls a process, which is not allowed in the Postponed region
// PROCESS-NOT: after
// ENTRY-NOT: after
// ENTRY: error: {{.*}}this changes an array of the design, which is not allowed in the Postponed region
// ENTRY-NOT: after
module top;
  class C;
    int map[int];
  endclass
  C c = new;
  mailbox #(int) box = new;
  semaphore keys = new(1);
  weak_reference #(C) reference = new(c);
  process main;
  function automatic int f_mailbox(mailbox #(int) m);
    return m.try_put(4);
  endfunction
  function automatic int f_semaphore(semaphore s);
    return s.try_get();
  endfunction
  function automatic int f_weak(weak_reference #(C) w);
    w.clear();
    return 1;
  endfunction
  function automatic int f_process(process p);
    p.kill();
    return 1;
  endfunction
  function automatic int value(const ref int v);
    return v;
  endfunction
  function automatic int f_entry();
    return value(c.map[3]);
  endfunction
  initial begin
    main = process::self();
    if ($test$plusargs("MAILBOX")) $strobe("%0d", f_mailbox(box));
    if ($test$plusargs("SEMAPHORE")) $strobe("%0d", f_semaphore(keys));
    if ($test$plusargs("WEAK")) $strobe("%0d", f_weak(reference));
    if ($test$plusargs("PROCESS")) $strobe("%0d", f_process(main));
    if ($test$plusargs("ENTRY")) $strobe("%0d", f_entry());
    #1 $display("after");
  end
endmodule
