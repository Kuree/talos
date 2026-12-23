// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe +value=3f +file=%t.txt | FileCheck %s

// An output or inout argument is assigned as by a blocking assignment, so it
// may be bits of a class property or of an element of a dynamic array, or a
// concatenation of these. So may the destination of a system task or function,
// which keeps its value where the call stores nothing (IEEE 1800-2023 8.5,
// 13.5, 21.3.3, 21.3.4, 21.6, 6.24.2).

module top;
  class item;
    logic [7:0] bits;
    struct packed {logic [3:0] high, low;} pair;
    logic [7:0] list[2], queue[$];

    function void give(output logic [3:0] x);
      x = 4'hb;
    endfunction
    task swap(inout logic [3:0] x);
      #1 x = ~x;
    endtask
    function void inside_();
      set(bits[7:4]);
    endfunction
  endclass

  typedef enum logic [3:0] {A = 1, B = 5} letter_t;

  function automatic void set(output logic [3:0] x);
    x = 4'ha;
  endfunction
  function automatic void set8(output logic [7:0] x);
    x = 8'h5c;
  endfunction
  function automatic void invert(inout logic [1:0] x);
    x = ~x;
  endfunction

  item it = new;
  letter_t letter;
  int i = 2, file;
  string name;

  initial begin
    it.bits = 8'h0f;
    it.pair = 0;
    it.list[1] = 0;
    it.queue = '{8'h11, 8'h22};
    // CHECK: af ac a0
    set(it.bits[7:4]);
    $write("%h ", it.bits);
    invert(it.bits[1:0]);
    $write("%h ", it.bits);
    invert(it.bits[i+:2]);
    $display("%h", it.bits);
    // CHECK-NEXT: 03 28 2a
    invert(it.pair.low[1:0]);
    $write("%h ", it.pair);
    set(it.list[1][5:2]);
    $write("%h ", it.list[1]);
    set(it.queue[1][3:0]);
    $display("%h", it.queue[1]);
    // CHECK-NEXT: 53 c1
    set8({it.pair.high, it.queue[0][7:4]});
    $display("%h %h", it.pair, it.queue[0]);
    // CHECK-NEXT: ab 5b ab
    it.give(it.bits[3:0]);
    $write("%h ", it.bits);
    it.swap(it.bits[7:4]);
    $write("%h ", it.bits);
    it.inside_();
    $display("%h", it.bits);

    // CHECK-NEXT: 1 af 0 af
    $write("%0d ", $value$plusargs("value=%h", it.bits[3:0]));
    $write("%h ", it.bits);
    $write("%0d ", $value$plusargs("other=%h", it.bits[3:0]));
    $display("%h", it.bits);
    // CHECK-NEXT: 7f 47 4142
    $sformat(it.bits[7:4], "%s", "7");
    $write("%h ", it.bits);
    $swrite(it.queue[0], "%s", "G");
    $write("%h ", it.queue[0]);
    void'($value$plusargs("file=%s", name));
    file = $fopen(name, "w+");
    $fwrite(file, "ABCD");
    void'($rewind(file));
    void'($fgets({it.bits, it.queue[1][7:0]}, file));
    $display("%h%h", it.bits, it.queue[1]);
    // CHECK-NEXT: 1 45
    void'($rewind(file));
    void'($fread(it.queue[0][7:0], file));
    $display("%0d %h", $cast(it.queue[0][3:0], 5), it.queue[0]);
    $fclose(file);
    $finish(0);
  end
endmodule
