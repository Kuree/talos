// RUN: talos -O0 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

`timescale 1ns / 1ns

module partial_conditional_paths(
    input wire [3:0] source,
    input wire enable,
    output wire [3:0] destination);
  assign destination = source;
  specify
    // Group 0: parallel low selection with both polarity spellings.
    if (enable)
      (source[1:0] +=> destination[1:0]) = 2;
    ifnone
      (source[1:0] -=> destination[1:0]) = 5;

    // Group 1: a different selection must have an independent ifnone set.
    if (enable)
      (source[3:2] -=> destination[3:2]) = 3;
    ifnone
      (source[3:2] +=> destination[3:2]) = 6;

    // Group 2: the same terminals as group 0 but a full connection. The
    // full connection adds the two cross-bit pairs.
    if (enable)
      (source[1:0] +*> destination[1:0]) = 2;
    ifnone
      (source[1:0] -*> destination[1:0]) = 5;
  endspecify
endmodule

module specify_partial_conditional_path;
  logic [3:0] source;
  logic enable;
  wire [3:0] destination;

  partial_conditional_paths dut(source, enable, destination);

  initial begin
    source = 4'b0000;
    enable = 1'b0;
    #7;
    if (destination !== 4'b0000)
      $fatal(1, "initial conditional partial paths did not settle");

    // The false `if` selects only low-range ifnone rules. A later change in
    // the high source window must neither activate nor cancel the low event.
    source[0] = 1'b1;
    #1;
    source[3] = 1'b1;
    #4;
    if (destination !== 4'b0001)
      $fatal(1, "outside-window change disturbed low ifnone deadline");
    #2;
    if (destination !== 4'b1001)
      $fatal(1, "selection-local high ifnone path did not mature");

    // True conditions exercise positive and negative polarity metadata on
    // masked parallel paths without inverting the propagated data value.
    enable = 1'b1;
    source[1] = 1'b1;
    #2;
    if (destination !== 4'b1011)
      $fatal(1, "positive-polarity partial condition did not apply");
    source[2] = 1'b1;
    #3;
    if (destination !== 4'b1111)
      $fatal(1, "negative-polarity partial condition did not apply");

    $display("PASSED");
    $finish;
  end
endmodule

// CHECK: PASSED

// Each rule keeps its own source selection and connection kind. Resolve
// ifnone for each corresponding bit pair (30.4.4.4).
// GROUP-COUNT-2: full = false{{.*}}input_lows = array<i64: 0>
// GROUP-COUNT-2: full = false{{.*}}input_lows = array<i64: 2>
// GROUP-COUNT-2: full = true{{.*}}input_lows = array<i64: 0>
// KIND-IF-COUNT-3: condition_kind = 1
// KIND-NONE-COUNT-3: condition_kind = 2
// POL-POS-COUNT-3: timing_polarity = 1
// POL-NEG-COUNT-3: timing_polarity = 2
// DRIVE: simulation.driver.drive_delayed_net
