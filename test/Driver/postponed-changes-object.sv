// RUN: not talos -O3 -DASSOC %s -o %t 2>&1 | FileCheck %s --check-prefix=ASSOC
// RUN: talos -O3 -DMAILBOX %s -o %t && not %t 2>&1 | FileCheck %s --check-prefix=MAILBOX
// RUN: talos -O0 -DSEMAPHORE %s -o %t && not %t 2>&1 | FileCheck %s --check-prefix=SEMAPHORE
// RUN: not talos -O3 -DQUEUE %s -o %t 2>&1 | FileCheck %s --check-prefix=QUEUE
// RUN: talos -O3 -DPROPERTY %s -o %t && not %t 2>&1 | FileCheck %s --check-prefix=PROPERTY
// RUN: talos -O3 -DOUTPUT %s -o %t && not %t 2>&1 | FileCheck %s --check-prefix=OUTPUT
// RUN: not talos -O3 -DSAME %s -o %t 2>&1 | FileCheck %s --check-prefix=SAME

// A method that changes an array, mailbox or semaphore in place changes a
// variable too, and a write counts also if nothing reads it. Each gets one
// error at the point of the write (IEEE 1800-2023 4.4.2.9, 7.9.2, 7.10.2,
// 15.3.4, 15.4.4).
module top;
  int map[int] = '{1:1}, list[$] = '{1}, unread, value;
  mailbox #(int) box = new;
  semaphore keys = new(1);
  class C;
    int names[string];
  endclass
  C c = new;
  function automatic void set(output int v);
    v = 3;
  endfunction
  function automatic int f_assoc();
    map.delete(1);
    return map.size();
  endfunction
  function automatic int f_mailbox();
    return box.try_put(4);
  endfunction
  function automatic int f_semaphore();
    return keys.try_get();
  endfunction
  function automatic int f_queue();
    return list.pop_back();
  endfunction
  function automatic int f_property();
    c.names.delete();
    return 1;
  endfunction
  function automatic int f_output();
    set(unread);
    return 1;
  endfunction
  function automatic int f_same();
    value = value;
    return value;
  endfunction
  initial begin
`ifdef ASSOC
    // ASSOC-NOT: error:
    // ASSOC: error: {{.*}}changes 'top.map' during $strobe
    // ASSOC-NOT: error:
    $strobe("%0d", f_assoc());
`endif
`ifdef MAILBOX
    // MAILBOX-NOT: error:
    // MAILBOX: error: {{.*}}changes a mailbox of the design
    // MAILBOX-NOT: error:
    $strobe("%0d", f_mailbox());
`endif
`ifdef SEMAPHORE
    // SEMAPHORE-NOT: error:
    // SEMAPHORE: error: {{.*}}changes a semaphore of the design
    // SEMAPHORE-NOT: error:
    $strobe("%0d", f_semaphore());
`endif
`ifdef QUEUE
    // QUEUE-NOT: error:
    // QUEUE: error: {{.*}}changes 'top.list' during $strobe
    // QUEUE-NOT: error:
    $strobe("%0d", f_queue());
`endif
`ifdef PROPERTY
    // PROPERTY-NOT: error:
    // PROPERTY: error: {{.*}}changes object property 'names' of the design during $strobe
    // PROPERTY-NOT: error:
    $strobe("%0d", f_property());
`endif
`ifdef OUTPUT
    // OUTPUT-NOT: error:
    // OUTPUT: error: {{.*}}changes 'top.unread' during $strobe
    // OUTPUT-NOT: error:
    $strobe("%0d", f_output());
`endif
`ifdef SAME
    // SAME-NOT: error:
    // SAME: error: {{.*}}changes 'top.value' during $strobe
    // SAME-NOT: error:
    $strobe("%0d", f_same());
`endif
  end
endmodule
