// RUN: talos --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 14.15, 9.4.2.3. At time 6, capture both indices of
// the slice through the virtual interface. Test the live qualifier at
// each sampled edge. A new execution of @ evaluates the indices again.
interface bus(input bit clk);
  bit [1:0][3:0] data;
  clocking cb @(posedge clk);
    input data;
  endclocking
endinterface

module top;
  bit clk, enable;
  bus a(clk), b(clk);
  virtual bus vif;
  int row, col = 1, calls, first, second;

  function automatic integer index_of(int i);
    calls++;
    return i;
  endfunction

  initial begin
    vif = a;
    #6;
    repeat (2) begin
      @(posedge vif.cb.data[index_of(row)][index_of(col) +: 2] iff enable);
      if (!first) first = $time;
      else second = $time;
    end
  end

  always #5 clk = !clk;
  initial begin
    a.data = '0;
    #7 enable = 1;
    #1 row = 1;
    #1 col = 2;
    #3 a.data[0][1] = 1;
    #10 a.data[1][2] = 1;
    #5 $display("first=%0d second=%0d calls=%0d", first, second, calls);
    $finish;
  end
  // CHECK: first=15 second=25 calls=4
endmodule
