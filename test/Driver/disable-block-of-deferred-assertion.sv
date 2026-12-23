// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A disable of an inner block cancels no report of a deferred assertion, also
// where the assertion is all that the block holds. A disable of the label of
// the assertion or of the outermost block of the procedure does (IEEE
// 1800-2023 16.4.4).

module top;
  bit value = 0;
  always @(value) begin : own_final
    begin : inner
      assert final (value) else $display("own final");
    end
    disable inner;
  end
  always @(value) begin : own_observed
    begin : inner
      assert #0 (value) else $display("own observed");
    end
    disable inner;
  end
  always @(value) begin : other
    begin : inner
      assert #0 (value) else $display("other");
    end
  end
  always @(value) #0 disable other.inner;
  always @(value) begin : own_label
    label : assert final (value) else $display("label");
    disable label;
  end
  always @(value) begin : other_label
    label : assert final (value) else $display("other label");
  end
  always @(value) #0 disable other_label.label;
  always @(value) begin : outermost
    assert final (value) else $display("outermost");
  end
  always @(value) #0 disable outermost;
  // CHECK-NOT: label
  // CHECK-NOT: outermost
  // CHECK-DAG: own final
  // CHECK-DAG: own observed
  // CHECK-DAG: other{{$}}
  // CHECK: end
  initial begin
    #1 value = 1;
    #1 value = 0;
    #1 $display("end");
    $finish(0);
  end
endmodule
