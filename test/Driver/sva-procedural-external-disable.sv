// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.14.6 (lrm-2023.txt:31423–31447, 31824–31835)
// flushes only pending procedural instances. A matured instance still waits
// for its leading clock even if its process scope is disabled later.
// Under 16.14.6.2 (31715–31719), exiting an inner scope by disable is
// not a flush point for the enclosing procedure.
module top;
  bit clk, queued, matured;
  int queued_failures, matured_failures, worker_tails;
  bit inner_ready, unrelated_ready;
  int inner_failures, inner_exits;
  int entries, stale_failures, fresh_passes;

  initial begin : pending_worker
    queued = 1;
    assert property (@(posedge clk) 1'b0) else queued_failures++;
    #10 worker_tails++;
  end

  initial begin : mature_worker
    matured = 1;
    assert property (@(posedge clk) 1'b0) else matured_failures++;
    #10 worker_tails++;
  end

  initial begin : enclosing_worker
    assert property (@(posedge clk) 1'b0) else inner_failures++;
    begin : inner
      inner_ready = 1;
      #10 worker_tails++;
    end
    inner_exits++;
    #20;
  end

  initial begin : unrelated_worker
    unrelated_ready = 1;
    #10 worker_tails++;
  end

  always begin : reentry_worker
    entries++;
    if (entries == 1)
      assert property (@(posedge clk) 1'b0) else stale_failures++;
    if (entries == 2)
      assert property (@(posedge clk) 1'b1) fresh_passes++;
    #20;
  end

  initial begin
    wait (queued && matured && inner_ready && unrelated_ready &&
          entries == 1);
    #0 begin
      disable unrelated_worker;
      disable enclosing_worker.inner;
      disable pending_worker;
      disable reentry_worker;
    end
    #1 disable mature_worker;
    #1 clk = 1;
    #1 disable enclosing_worker;
    #8 $display("pending=%0d matured=%0d worker_tails=%0d",
                 queued_failures, matured_failures, worker_tails);
    $display("inner=%0d inner_exit=%0d entries=%0d stale=%0d fresh=%0d",
             inner_failures, inner_exits, entries, stale_failures, fresh_passes);
    $finish;
  end
endmodule

// CHECK: pending=0 matured=1 worker_tails=0
// CHECK-NEXT: inner=1 inner_exit=1 entries=2 stale=0 fresh=1
