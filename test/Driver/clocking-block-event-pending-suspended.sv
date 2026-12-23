// A process that the clocking event wakes waits for the clocking block event of
// the same time step (IEEE 1800-2023 14.10). Suspended before that event and
// resumed after it, the process missed it and waits for the next one (9.7).

// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

interface bus;
  bit clock;
  clocking cb @(posedge clock);
  endclocking
endinterface

module top;
  bit enable = 1;
  bus b();
  virtual bus v = b;
  default clocking own @(posedge b.clock);
  endclocking
  process waiter[5];
  string seen[5];
  function automatic void log(int row);
    seen[row] = {seen[row], $sformatf(" %0t", $time)};
  endfunction

  initial begin
    waiter[0] = process::self();
    forever begin @(posedge b.clock); @(b.cb); log(0); end
  end
  initial begin
    waiter[1] = process::self();
    forever begin @(posedge b.clock); @(b.cb iff enable); log(1); end
  end
  initial begin
    waiter[2] = process::self();
    forever begin @(posedge b.clock); @(v.cb); log(2); end
  end
  initial begin
    waiter[3] = process::self();
    forever begin @(posedge b.clock); @(v.cb iff enable); log(3); end
  end
  initial begin
    waiter[4] = process::self();
    forever begin @(posedge b.clock); ##1; log(4); end
  end

  always #5 b.clock = !b.clock;
  initial begin
    // Suspended across the block event at 15.
    #15 #0 #0 foreach (waiter[i]) waiter[i].suspend();
    #2 foreach (waiter[i]) waiter[i].resume();
    // Suspended and resumed before the block event at 35.
    #18 #0 #0 foreach (waiter[i]) waiter[i].suspend();
    #0 foreach (waiter[i]) waiter[i].resume();
    #12 foreach (seen[i]) $display("%0d%s", i, seen[i]);
    $finish;
  end
endmodule

// CHECK: 0 5 25 35 45{{$}}
// CHECK-NEXT: 1 5 25 35 45{{$}}
// CHECK-NEXT: 2 5 25 35 45{{$}}
// CHECK-NEXT: 3 5 25 35 45{{$}}
// CHECK-NEXT: 4 5 25 35 45{{$}}
