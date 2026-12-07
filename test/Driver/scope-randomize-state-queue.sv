// RUN: talos --execution-tier=native %s -o %t
// RUN: %t --seed=13 | FileCheck %s

// CHECK: counts=36,29,31
// CHECK-NEXT: updated=55
// CHECK-NEXT: empty=0 retained=55
// CHECK-NEXT: wildcard=13
// CHECK-NEXT: wildcard-miss=0 retained=13
// CHECK-NEXT: signed selected=-7
// CHECK-NEXT: unsigned element selected=9
// CHECK-NEXT: unsigned target selected=9
// CHECK-NEXT: array selected=-9

// State queue elements participate in set membership (11.4.13 and 18.12,
// lrm-2023.txt:18602–18625,36575–36582).
module top;
  int values[$] = {11, 22, 33, 11};
  int selected;
  int counts[3];
  logic [3:0] patterns[$] = {4'b1x0z};
  logic signed [3:0] signed_values[$] = {4'sb1001};
  logic [3:0] unsigned_values[$] = {4'b1001};
  int unsigned unsigned_selected;
  int array_values[] = '{-9};
  bit [3:0] exact;
  bit empty_result;
  initial begin
    repeat (96) begin
      if (!std::randomize(selected) with { selected inside {values}; })
        $fatal(1, "state membership failed");
      case (selected)
        11: counts[0]++;
        22: counts[1]++;
        33: counts[2]++;
        default: $fatal(1, "selected a value outside the queue");
      endcase
    end
    $display("counts=%0d,%0d,%0d", counts[0], counts[1], counts[2]);
    values = {55};
    if (!std::randomize(selected) with { selected inside {values}; })
      $fatal(1, "updated membership failed");
    $display("updated=%0d", selected);
    values.delete();
    empty_result = std::randomize(selected) with { selected inside {values}; };
    $display("empty=%0b retained=%0d", empty_result, selected);
    if (!std::randomize(exact) with { exact inside {patterns}; exact == 13; })
      $fatal(1, "queue wildcard rejected a match");
    $display("wildcard=%0d", exact);
    empty_result = std::randomize(exact) with {
      exact inside {patterns}; exact == 14;
    };
    $display("wildcard-miss=%0b retained=%0d", empty_result, exact);
    if (!std::randomize(selected) with { selected inside {signed_values}; })
      $fatal(1, "signed queue membership failed");
    $display("signed selected=%0d", selected);
    if (!std::randomize(selected) with { selected inside {unsigned_values}; })
      $fatal(1, "unsigned queue membership failed");
    $display("unsigned element selected=%0d", selected);
    if (!std::randomize(unsigned_selected) with {
      unsigned_selected inside {signed_values};
    })
      $fatal(1, "unsigned left operand membership failed");
    $display("unsigned target selected=%0d", unsigned_selected);
    if (!std::randomize(selected) with { selected inside {array_values}; })
      $fatal(1, "array membership failed");
    $display("array selected=%0d", selected);
    $finish;
  end
endmodule
