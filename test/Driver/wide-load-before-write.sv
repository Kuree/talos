// RUN: talos -O2 --execution-tier=native %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O2 --execution-tier=native -flto %s -o %t.lto.exe
// RUN: %t.lto.exe | FileCheck %s
// RUN: talos -O2 --execution-tier=native --top=selected_twice %s -o %t.twice.exe
// RUN: %t.twice.exe | FileCheck %s --check-prefix=TWICE

// A value of more than 128 bits that is read before a write keeps the old
// contents when a selection uses it after the write. LLVM moves the load past
// the write on AArch64 processors such as Cortex-X925, see
// test/LLVM/codegenprepare-select-load-bug.ll.

// The memory word is read as 9: 9 + 100.
module memory_word;
  bit clk = 0;
  int sel = 1, i = 2;
  bit [255:0] mem[8], q, b = 7, d = 100;
  always @(posedge clk) begin
    automatic bit [255:0] old;
    old = mem[i];
    mem[i] = b;
    q = ((sel == 1) ? old : 256'd0) + d;
  end
  always @(negedge clk) sel = sel ^ 1;
  initial begin
    mem[2] = 9;
    #1 clk = 1;
    #1 $display("memory %0d", q);
  end
endmodule

// The value goes through two selections, which moved only where this module is
// alone: 7 | 8.
module selected_twice;
  bit [255:0] a = 1, b = 7, x = 3, q = 8;
  int first = 0, second = 1;
  initial begin
    automatic bit [255:0] old;
    #1;
    repeat (3) begin
      old = a & {256{first == 1}};
      if (first != 1) old = b;
      a = x + 19;
      b = x + 34;
      q = ((second == 1) ? old : x) | q;
      first = first ^ 1;
      second = second ^ 1;
      #10;
    end
  end
  initial #5 $display("twice %0d", q);
endmodule

// The force makes the task read the elements through the runtime, each into a
// buffer that ends at once: 1 + 1 + 1.
module array_sum;
  logic [129:0] k0 = 1, k1 = 1, x0, v5;
  logic [129:0] v3[3];
  bit [129:0] b1;
  initial body;
  task body;
    v3 = '{k0, k0, k1};
    $display("sum %0d", v3.sum());
    v5 = x0;
    force v5 = b1;
    #1;
  endtask
endmodule

// CHECK-DAG: sum 3
// CHECK-DAG: memory 109
// CHECK-DAG: twice 15
// TWICE: twice 15
