// RUN: talos -O0 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

module native_fixed_array_ordering_compact;
  int values[4096];
  int total;

  initial begin
    foreach (values[index])
      values[index] = index;
    // IEEE 1800-2023 7.12.2 applies ordering methods to fixed unpacked
    // arrays. Lowering this extent must remain counted rather than emitting
    // one compiler operation for each element.
    values.reverse();
    assert (values[0] == 4095 && values[4095] == 0);
    total = values[0] + values[4095];
    assert (total == 4095);
    $display("fixed-array-ordering-compact-pass");
    $finish;
  end
endmodule

// CHECK: fixed-array-ordering-compact-pass
