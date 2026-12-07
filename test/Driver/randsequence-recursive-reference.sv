// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Each recursive activation aliases its own actuals (18.17 and 18.17.7,
// lrm-2023.txt:37162–37169,37441–37447). The read-only alias sees changes
// to the actual (13.5.2, lrm-2023.txt:22624–22625).
module top;
  class Counter;
    int value = 2;
  endclass

  initial begin
    automatic int local_value = 1;
    automatic Counter counter = new;
    automatic int sum = 0;
    automatic int interrupted = 0;
    randsequence (main)
      main : produce(local_value, counter.value, 2, local_value);
      produce(ref int first, ref int other, input int depth, const ref int view) :
        { first += depth;
          if (view != first) $fatal(1, "const ref lost its alias"); }
        if (depth > 0) produce(other, first, depth-1, other)
        { if (view != first) $fatal(1, "const ref was not restored");
          first += 10;
          if (depth == 2) $display("recursive refs=%0d,%0d", first, other); };
    endsequence
    randsequence (control)
      control : sum_values(2);
      sum_values(input int depth) :
        { sum += depth; } if (depth > 0) sum_values(depth-1);
    endsequence
    $display("value-only sum=%0d", sum);

    // Break leaves the complete sequence (18.17.6, lrm-2023.txt:37379–37383).
    repeat (2) begin
      randsequence (stop_case)
        stop_case : bounce(interrupted, 2) { $fatal(1, "break left only a production"); };
        bounce(ref int value, input int depth) :
          { value++; if (depth == 0) break; }
          bounce(value, depth-1)
          { $fatal(1, "break returned to the caller"); };
      endsequence
    end
    $display("break count=%0d", interrupted);
    $finish;
  end
endmodule

// CHECK: recursive refs=23,13
// CHECK-NEXT: value-only sum=3
// CHECK-NEXT: break count=6
