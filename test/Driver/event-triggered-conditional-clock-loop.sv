// RUN: talos -O3 %s -o %t.exe && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag
// RUN: talos -O3 --vpi=full %s -o %t.full && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.full > %t.full.out 2> %t.full.diag
// RUN: FileCheck %s < %t.full.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.full.diag
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 10.3, 15.5.3: a clocked process that can trigger an event, and
// a continuous assignment that reads the event together with a clocked
// variable, keep the exclusive clock loop. Only the time step of a trigger and
// the next one run in the runtime. The assignment sees a trigger together with
// what the process assigns after it.

module top;
  event e, never;
  bit clk;
  int q, up, down, t0, t1, changes;
  bit flag;
  wire y = e.triggered;
  wire masked = never.triggered & q[1];
  wire same = ~(e.triggered ^ flag);

  always #4 clk = ~clk;
  always @(posedge clk) begin
    q <= q + 1;
    if (q == 50 || q == 80) begin
      ->e;
      flag = ~flag;
    end
    if (q == 1000) ->never;
  end
  always @(same) if ($time) changes++;
  always @(posedge y) begin up++; t0 = $time; end
  always @(negedge y) if ($time) begin down++; t1 = $time; end

  initial begin
    #1001 $display("q=%0d up=%0d down=%0d t0=%0d t1=%0d %b%b %0d", q, up, down,
                   t0, t1, y, masked, changes);
    $finish(0);
  end
endmodule

// CHECK: q=125 up=2 down=2 t0=644 t1=648 00 2
// DIAG: aot_fallbacks=0 {{.*}}periodic_slot_drains=0{{$}}
