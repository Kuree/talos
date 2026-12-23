// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A disable of the outermost block of a procedure cancels the pending reports
// of its deferred assertions, also when another process executes it after the
// block has ended, and those of functions that the block called, in the
// instance that it names only (IEEE 1800-2023 16.4.4, 16.4.5).

module leaf (
    input bit value,
    input bit clear
);
  function void check;
    assert #0 (value) else $display("%m");
  endfunction
  always @(value) begin : calls
    check;
  end
  always @(value) begin : holds
    if (!value) begin
      assert final (value) else $display("%m");
    end
  end
  always @(clear, value) #0 if (clear) begin
    disable calls;
    disable holds;
  end
endmodule

module top;
  bit value = 0;
  int count;
  leaf kept (value, 1'b0), cleared (value, 1'b1);

  always @(value) begin : observed
    first : assert #0 (value) else $display("observed");
    count++;
  end
  always @(value) #0 disable observed;
  always @(value) begin : postponed
    assert final (value) else $display("postponed");
    count++;
  end
  always @(value) #0 disable postponed;
  initial begin : once
    #2 assert final (0) else $display("once");
  end
  initial #2 #0 disable once;

  // CHECK-NOT: {{observed|postponed|once|cleared}}
  // CHECK: top.kept.check
  // CHECK-NOT: {{observed|postponed|once|cleared}}
  // CHECK: top.kept.holds
  // CHECK-NOT: {{observed|postponed|once|cleared}}
  // CHECK: end
  initial begin
    #1 value = 1;
    #1 value = 0;
    #1 $display("end");
    $finish(0);
  end
endmodule
