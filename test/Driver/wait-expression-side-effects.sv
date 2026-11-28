// RUN: talos %s -o %t
// RUN: %t | FileCheck %s --implicit-check-not=FAIL

// IEEE 1800-2023 9.4.2: a waiter is not waiting while its wait expression
// runs, so the expression's own writes do not wake it; its other clauses read
// them as their previous values. A block the expression enters and disables
// is left by the expression alone (9.6.2), and $exit in the expression ends
// the waiter's program as the waiter, which ends the simulation once no
// program is left (24.7).

// CHECK-DAG: t=2 counts woke after 2 evaluations
// CHECK-DAG: t=2 skips woke
// CHECK: t=3 sum woke
// CHECK-NEXT: t=4 posedge d after own write
// CHECK-NEXT: t=5 writer continues
// CHECK-NEXT: final t=5
module top;
  logic go = 0, x = 0;
  int evaluations = 0;
  function automatic bit counts();
    evaluations++;
    return go;
  endfunction
  function automatic bit skips();
    begin : outer
      begin : inner
        if (x)
          disable inner;
      end
    end
    return go;
  endfunction
  initial begin
    wait (counts());
    $display("t=%0t counts woke after %0d evaluations", $time, evaluations);
  end
  initial begin
    wait (skips());
    $display("t=%0t skips woke", $time);
  end
  initial begin
    #1 x = 1;
    #1 go = 1;
  end

  bit c = 0, d = 1;
  function automatic bit lower(bit value);
    if (value)
      d = 0;
    return 0;
  endfunction
  initial begin
    @(lower(c) or posedge d);
    $display("t=%0t posedge d after own write", $time);
  end
  initial begin
    #3 c = 1;
    #1 d = 1;
  end

  // The other clause still sees the publication that woke the evaluation.
  int base = 0, offset = 0;
  function automatic int bump(int value);
    offset = value + 1;
    return 0;
  endfunction
  initial begin
    @(bump(base) or (base + offset));
    $display("t=%0t sum woke", $time);
  end
  initial #3 base = 1;
  final $display("final t=%0t", $time);
endmodule

program automatic leaver;
  logic leave_go = 0;
  function automatic bit leave();
    $exit;
    return 1;
  endfunction
  initial begin
    wait (leave_go && leave());
    $display("FAIL: after $exit");
  end
  initial begin
    #5 leave_go = 1;
    $display("t=%0t writer continues", $time);
    #1 $display("FAIL: writer after $exit");
  end
endprogram
