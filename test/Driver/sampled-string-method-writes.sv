// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Each method writes its receiver (6.16.2, 6.16.11, 6.16.12).
module top;
  bit clk;
  string a = "3", b = "3", h = "3";
  function automatic int read_strings(const ref int index);
    return 100*(a.getc(index)-48) + 10*b.atoi() + h.atohex();
  endfunction
  always @(posedge clk)
    for (int i = 0; i < 1; ++i)
      $display("%0d", $past(read_strings(i), 2));
  initial for (int n = 4; n < 9; ++n) begin
    #1 clk = 1;
    #1 clk = 0;
    a.putc(0, 48+n);
    b.itoa(n);
    h.hextoa(n);
  end
endmodule

// CHECK-COUNT-3: 333
// CHECK-NEXT: 444
// CHECK-NEXT: 555
