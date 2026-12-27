// RUN: %talos -O3 --vpi=off --mlir-timing %s -o %t 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Startup only compares its handle (9.7). The same function also runs in
// processes subject to kill or disable (9.6.2–3). The disabled block's
// continuation runs, but no cancelled branch reaches the deadline.
// PLAN: talos native eligibility: eligible=1
// CHECK: finished=1
// CHECK: bad=0 tail=2 count=3
module startup_process_control;
  function automatic bit identified();
    return process::self() != null;
  endfunction
  bit startup = identified();
  process parent;
  bit clk, bad;
  int tail, r[32];
  always #5 clk = !clk;
  for (genvar i = 0; i < 32; i++)
    always_ff @(posedge clk) r[i] <= r[i] + 1;

  task automatic launch();
    fork
      begin
        if (!identified()) bad = 1;
        fork
          begin #10 bad = 1; end
        join_none
      end
    join_none
  endtask

  initial begin
    if (!identified()) bad = 1;
    parent = process::self();
    launch();
  end
  initial begin
    launch();
    #2 disable fork;
  end
  initial begin
    begin : victim
      if (!identified()) bad = 1;
      @(posedge clk) bad = 1;
    end
    tail = $time;
  end
  initial begin
    #2;
    $display("finished=%0d", parent.status() == process::FINISHED);
    parent.kill();
    disable startup_process_control.victim;
    #30;
    $display("bad=%0d tail=%0d count=%0d startup=%0d", bad, tail, r[0], startup);
    $finish;
  end
endmodule
