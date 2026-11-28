// RUN: talos %s -o %t
// RUN: %t | FileCheck %s --implicit-check-not=FAIL

// IEEE 1800-2023 4.5, 9.4.3: a waiting process evaluates its event expression
// when it runs, after the process whose write woke it has suspended. An
// expression that may control a process (9.6, 9.7) is evaluated there, as the
// waiter: it may kill the waiter, an ancestor of it or the writer, and
// disable the block the waiter waits in. An evaluation that finds no
// occurrence leaves the waiter waiting, and the waiter's own writes during it
// do not resume it (9.4.2).

// CHECK: t=2 self status 4
// CHECK-NEXT: t=4 parent status 4
// CHECK-NEXT: t=5 writer continues
// CHECK-NEXT: t=5 writer status 4
// CHECK-NEXT: t=10 guarded woke 1
// CHECK-NEXT: t=13 guarded status 4 after 2 guards
// CHECK-NEXT: t=21 posedge after 3 evaluations
// CHECK-NEXT: t=22 pure clause after 4 evaluations
// CHECK-NEXT: t=32 owner after block
// CHECK-NEXT: t=36 both status 4
// CHECK-NEXT: t=40 DONE
module top;
  function automatic bit die(process target);
    target.kill();
    return 1;
  endfunction

  // The expression kills its own waiter.
  process self_waiter;
  logic self_go = 0;
  initial begin
    self_waiter = process::self();
    wait (self_go && die(self_waiter));
    $display("FAIL: self kill");
  end

  // It kills an ancestor of the waiter, and with it the waiter.
  process parent;
  logic parent_go = 0;
  initial begin
    parent = process::self();
    fork
      begin
        wait (parent_go && die(parent));
        $display("FAIL: ancestor kill");
      end
    join
    $display("FAIL: parent after kill");
  end

  // It kills the writer that woke the waiter, once the writer suspended.
  process writer;
  logic writer_go = 0;
  initial begin
    wait (writer_go && die(writer));
    $display("t=%0t writer status %0d", $time, writer.status());
  end
  initial begin
    writer = process::self();
    #5 writer_go = 1;
    $display("t=%0t writer continues", $time);
    #0 $display("FAIL: writer after kill");
  end

  // An iff guard kills its waiter on its second evaluation.
  process guarded;
  logic clk = 0;
  int guards = 0;
  function automatic bit guard();
    if (++guards == 2)
      guarded.kill();
    return 1;
  endfunction
  initial begin
    guarded = process::self();
    forever begin
      @(posedge clk iff guard());
      $display("t=%0t guarded woke %0d", $time, guards);
    end
  end

  // An expression that may kill (never here) counts its evaluations.
  process bystander;
  logic x = 1, y = 0;
  int evaluations = 0;
  function automatic logic track(logic value);
    if (++evaluations == 0)
      bystander.kill();
    return value;
  endfunction
  initial begin
    bystander = process::self();
    #50 $display("FAIL: bystander outlived the run");
  end
  initial begin
    @(posedge track(x));
    $display("t=%0t posedge after %0d evaluations", $time, evaluations);
    @(posedge track(x) or y);
    $display("t=%0t pure clause after %0d evaluations", $time, evaluations);
  end

  // It disables the block its waiter waits in, which ends the waiter.
  logic stop_go = 0;
  function automatic bit stop();
    disable top.stopped;
    return 1;
  endfunction
  initial begin : stopped
    wait (stop_go && stop());
    $display("FAIL: disabled wait");
  end

  // It disables the block its forked waiter inherits from the block's owner:
  // the waiter ends, and the owner goes on after the block.
  logic fork_go = 0;
  function automatic bit stop_owner();
    disable top.owner.blk;
    return 1;
  endfunction
  initial begin : owner
    begin : blk
      fork
        begin
          wait (fork_go && stop_owner());
          $display("FAIL: forked waiter after disable");
        end
      join_none
      #100 $display("FAIL: owner block after disable");
    end
    $display("t=%0t owner after block", $time);
  end

  // It disables the block its waiter waits in and then kills the waiter: the
  // waiter ends rather than going on after the block.
  process both_waiter;
  logic both_go = 0;
  function automatic bit leave_block();
    disable top.both.blk;
    return 1;
  endfunction
  initial begin : both
    both_waiter = process::self();
    begin : blk
      wait (both_go && leave_block() && die(both_waiter));
      $display("FAIL: waiter in block after disable and kill");
    end
    $display("FAIL: waiter after block after disable and kill");
  end

  initial begin
    #1 self_go = 1;
    #1 $display("t=%0t self status %0d", $time, self_waiter.status());
    #1 parent_go = 1;
    #1 $display("t=%0t parent status %0d", $time, parent.status());
    #6 clk = 1;
    #1 clk = 0;
    #1 clk = 1;
    #1 $display("t=%0t guarded status %0d after %0d guards", $time,
                guarded.status(), guards);
    #7 x = 0;
    #1 x = 1;
    #1 x = 0;
    y = 1;
    #8 stop_go = 1;
    #2 fork_go = 1;
    #2 both_go = 1;
    #2 $display("t=%0t both status %0d", $time, both_waiter.status());
    #4 $display("t=%0t DONE", $time);
    $finish;
  end
endmodule
