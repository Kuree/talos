// RUN: not talos -O3 -DASSOC %s -o %t 2>&1 | FileCheck %s --check-prefix=ASSOC
// RUN: not talos -O3 -DMAILBOX %s -o %t 2>&1 | FileCheck %s --check-prefix=MAILBOX
// RUN: not talos -O0 -DSEMAPHORE %s -o %t 2>&1 | FileCheck %s --check-prefix=SEMAPHORE
// RUN: not talos -O3 -DQUEUE %s -o %t 2>&1 | FileCheck %s --check-prefix=QUEUE
// RUN: not talos -O3 -DPROPERTY %s -o %t 2>&1 | FileCheck %s --check-prefix=PROPERTY
// RUN: not talos -O3 -DOUTPUT %s -o %t 2>&1 | FileCheck %s --check-prefix=OUTPUT
// RUN: not talos -O3 -DSAME %s -o %t 2>&1 | FileCheck %s --check-prefix=SAME

// A method that changes an array, mailbox or semaphore in place changes a
// variable too, and a write counts also if nothing reads it. Each gets one
// error at each optimization level (IEEE 1800-2023 4.4.2.9, 7.9.2, 7.10.2,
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
    // ASSOC: [[@LINE+3]]:{{[0-9]+}}): error: this changes 'top.map', which is not allowed in the Postponed region
    // ASSOC-NEXT: note: it happens here
    // ASSOC-NOT: error:
    $strobe("%0d", f_assoc());
`endif
`ifdef MAILBOX
    // MAILBOX-NOT: error:
    // MAILBOX: [[@LINE+3]]:{{[0-9]+}}): error: this changes 'top.box', which is not allowed in the Postponed region
    // MAILBOX-NEXT: note: it happens here
    // MAILBOX-NOT: error:
    $strobe("%0d", f_mailbox());
`endif
`ifdef SEMAPHORE
    // SEMAPHORE-NOT: error:
    // SEMAPHORE: [[@LINE+3]]:{{[0-9]+}}): error: this changes 'top.keys', which is not allowed in the Postponed region
    // SEMAPHORE-NEXT: note: it happens here
    // SEMAPHORE-NOT: error:
    $strobe("%0d", f_semaphore());
`endif
`ifdef QUEUE
    // QUEUE-NOT: error:
    // QUEUE: [[@LINE+3]]:{{[0-9]+}}): error: this changes 'top.list', which is not allowed in the Postponed region
    // QUEUE-NEXT: note: it happens here
    // QUEUE-NOT: error:
    $strobe("%0d", f_queue());
`endif
`ifdef PROPERTY
    // PROPERTY-NOT: error:
    // PROPERTY: [[@LINE+3]]:{{[0-9]+}}): error: this changes 'names', which is not allowed in the Postponed region
    // PROPERTY-NEXT: note: it happens here
    // PROPERTY-NOT: error:
    $strobe("%0d", f_property());
`endif
`ifdef OUTPUT
    // OUTPUT-NOT: error:
    // OUTPUT: [[@LINE+3]]:{{[0-9]+}}): error: this changes 'top.unread', which is not allowed in the Postponed region
    // OUTPUT-NEXT: note: it happens here
    // OUTPUT-NOT: error:
    $strobe("%0d", f_output());
`endif
`ifdef SAME
    // SAME-NOT: error:
    // SAME: [[@LINE+3]]:{{[0-9]+}}): error: this changes 'top.value', which is not allowed in the Postponed region
    // SAME-NEXT: note: it happens here
    // SAME-NOT: error:
    $strobe("%0d", f_same());
`endif
  end
endmodule
