// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.4. The assignment returns a constant (11.3.6).
// Formatting a string uses the current $timeformat (20.4.3), whereas
// the %t of the display task uses the one in effect when it runs.
`timescale 1ns/1ns
module top;
  int a[4], i, keys = 1, calls, message;
  semaphore s = new(2);
  mailbox #(int) m = new;
  function automatic int count();
    calls++;
    return keys;
  endfunction

  initial begin
    #2 $timeformat(-9, 0, "A", 0);
    assert #0 (1) $display("observed %0d %s %0t", (a[i++] = 5),
                           $sformatf("%0t", $time), $time);
    assert final (0) else $display("final %0d %s", (a[i++] = 6),
                                   $sformatf("%0t", $time));
    // get takes an input for a semaphore and a ref for a mailbox
    // (15.3.3, 15.4.5). Disable cancels only the report (16.4.4).
    m.put(23);
    assert #0 (1) m.get(message);
    assert #0 (1) s.get(count());
    cancel: assert #0 (1) s.get(count());
    disable cancel;
    $display("before %0d %0d", i, calls);
    keys = 2;
    $timeformat(-9, 0, "B", 0);
    #1 $display("after %0d %0d %0d %0d", i, calls, s.try_get(1), message);
  end
endmodule

// CHECK: before 2 2
// CHECK-NEXT: observed 5 2A 2B
// CHECK-NEXT: final 6 2A
// CHECK-NEXT: after 2 2 1 23
