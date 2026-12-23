// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s --check-prefix=OK
// RUN: not %t +case=1 2>&1 | FileCheck %s --check-prefix=REPEAT
// RUN: not %t +case=2 2>&1 | FileCheck %s --check-prefix=REPEATS
// RUN: not %t +case=3 2>&1 | FileCheck %s --check-prefix=SIZE
// RUN: not %t +case=4 2>&1 | FileCheck %s --check-prefix=VALUES
// RUN: not %t +case=5 2>&1 | FileCheck %s --check-prefix=BINS

// The bounds of a repetition and the size of an array of bins can depend on the
// arguments of the covergroup. IEEE 1800-2023 19.5.1 and 19.5.2 give no meaning to
// a transition that is repeated zero times or to an array without bins, and an
// array with a bin for each of too many values does not fit in memory.
// OK: created 1 1 100.00
// REPEAT: error: transition bin 't' has a repetition range that is not a range of positive numbers
// REPEATS: error: transition bin 'ta' has a repetition range that is not a range of positive numbers
// SIZE: error: the size of bin array 'w' is not a positive number
// VALUES: error: bin array 'v' expands to more than 1048576 bins
// BINS: error: bin array 'w' expands to more than 1048576 bins
module top;
  bit [2:0] x;
  bit [31:0] y;
  int k;
  covergroup repeated(int low, int high);
    coverpoint x { bins t = (1 => 2 [*low:high]); }
  endgroup
  covergroup repeats(int low);
    coverpoint x { bins ta[] = (1 => 2 [*low]); }
  endgroup
  covergroup values(int last);
    coverpoint y { bins v[] = {[0:last]}; }
  endgroup
  covergroup sized(int size);
    coverpoint y { bins w[size] = {[0:$]}; }
  endgroup
  repeated r;
  repeats a;
  values v;
  sized s;
  initial begin
    void'($value$plusargs("case=%d", k));
    case (k)
      1: r = new(0, 1);
      2: a = new(0);
      3: s = new(0);
      4: v = new(1 << 21);
      5: s = new(1 << 24);
    endcase
    r = new(1, 2); a = new(1); v = new(1); s = new(2);
    y = 1; v.sample(); y = 0; v.sample();
    $display("created %0d %0d %0.2f", r != null, s != null, v.get_inst_coverage());
  end
endmodule
