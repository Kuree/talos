module top;
  bit clk, ready = 1;
  int passed, wrong, failed;

  property succeeds;
    @(posedge clk) ready;
  endproperty

  import "DPI-C" context function void inspect_expect(int first_line);

  always #1 clk = ~clk;
  initial begin : scenario
    inspect_expect(`__LINE__ + 1);
    expect (succeeds)
      passed = 1;
    else
      wrong = 2;
    expect (@(posedge clk) !ready) else failed = 3;
    $display("outcomes=%0d,%0d,%0d", passed, wrong, failed);
    $finish;
  end
endmodule
