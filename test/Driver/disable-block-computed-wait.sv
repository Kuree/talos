// RUN: talos %s -o %t
// RUN: %t | FileCheck %s --implicit-check-not=FAIL

// IEEE 1800-2023 9.6.2: disabling a named block a process waits in resumes
// the process after the block, also when it waits at a computed wait (an
// expression calling a function), whether another process disables the block
// or the waiting process's own wait expression does (9.4.3).

// CHECK: t=1 disabler continues
// CHECK-NEXT: t=1 disabled continues
// CHECK-NEXT: t=2 disabled later
// CHECK-NEXT: t=3 self-disabled continues
// CHECK-NEXT: t=4 self-disabled later
// CHECK-NEXT: t=10 DONE
module top;
  logic go = 0, self_go = 0;
  int k = 0;
  function automatic bit pure_f();
    return k == 0;
  endfunction
  function automatic bit stop();
    disable top.self_disabled.blk;
    return 1;
  endfunction

  initial begin : disabled
    begin : blk
      wait (go && pure_f());
      $display("FAIL: disabled wait");
    end
    $display("t=%0t disabled continues", $time);
    #1 $display("t=%0t disabled later", $time);
  end

  initial begin : self_disabled
    begin : blk
      wait (self_go && stop());
      $display("FAIL: self-disabled wait");
    end
    $display("t=%0t self-disabled continues", $time);
    #1 $display("t=%0t self-disabled later", $time);
  end

  initial begin
    #1 disable top.disabled.blk;
    $display("t=%0t disabler continues", $time);
    #2 self_go = 1;
    #7 $display("t=%0t DONE", $time);
  end
endmodule
