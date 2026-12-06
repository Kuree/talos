// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.10 and 16.11 permit increment and decrement match items
// on local variables (lrm-2023.txt:28189–28200, 28532–28539). A later match
// observes the updated value, including after a postfix increment.
module top;
  bit clk, start = 1, wrap_start = 1;
  int updated_hits, assigned_hits, overlapping_hits;
  int signed_wrap_hits, unsigned_wrap_hits, counter;
  always #1 clk = ~clk;
  always @(posedge clk) counter += 3;

  property updates;
    int n;
    @(posedge clk) (start, n = 1) ##1 (n == 1, n++) ##1 (n == 2, ++n)
        ##1 (n == 3, n--) ##1 (n == 2, --n) ##1 n == 1;
  endproperty

  property assignments;
    int n;
    @(posedge clk) (start, n = 7) ##1 n == 7;
  endproperty

  property overlapping;
    int n;
    // The spacing makes another attempt's value differ even after a single ++.
    @(posedge clk) (1, n = counter) ##1 (1, n++) ##1 n == counter - 5;
  endproperty

  property signed_wrap;
    byte b;
    @(posedge clk) (wrap_start, b = 8'sd127) ##1 (1, b++) ##1 b == -128;
  endproperty

  property unsigned_wrap;
    byte unsigned b;
    @(posedge clk) (wrap_start, b = 8'd0) ##1 (1, b--) ##1 b == 8'hff;
  endproperty

  cover property (overlapping) overlapping_hits++;
  cover property (signed_wrap) signed_wrap_hits++;
  cover property (unsigned_wrap) unsigned_wrap_hits++;
  cover property (updates) updated_hits++;
  cover property (assignments) assigned_hits++;

  initial begin
    #2 start = 0;
    #4 wrap_start = 0;
    #14 $display("updated=%0d assigned=%0d overlap=%0d signed=%0d unsigned=%0d",
                 updated_hits, assigned_hits, overlapping_hits,
                 signed_wrap_hits, unsigned_wrap_hits);
    $finish;
  end
endmodule

// CHECK: updated=1 assigned=1 overlap=8 signed=3 unsigned=3
