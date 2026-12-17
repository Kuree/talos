// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 7.4.5: writing to an array with an invalid index performs no
// operation. In the bytecode tier a string store to an element of a
// fixed-size array, static or automatic, through an X or out-of-range index
// is dropped instead of ending the run.
module top;
  string sa[2] = '{"ab", "cd"};
  logic [3:0] jx = 4'bx;
  int four = 4;

  task automatic local_array();
    string la[2] = '{"ij", "kl"};
    la[jx] = "zz";
    la[four][0] = "z";
    $display("la=%p", la);
  endtask

  initial begin
    sa[jx] = "zz";
    sa[four] = "zz";
    sa[jx][0] = "z";
    local_array();
    $display("sa=%p", sa);
  end
endmodule

// CHECK: la='{"ij", "kl"}
// CHECK-NEXT: sa='{"ab", "cd"}
