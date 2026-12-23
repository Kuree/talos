// RUN: talos -O3 %s -o %t && %t > %t.out && FileCheck %s < %t.out
// RUN: talos -O3 --two-state %s -o %t.two && %t.two > %t.two.out && FileCheck %s < %t.two.out

// The assertion's inputs are copies, so the runtime moves the canonical value
// plane onto the generated state image after the string variables were
// registered as roots. The collector must find them in the plane's new place
// (IEEE 1800-2023 6.16). The array makes the old plane large enough for its
// pages to be unmapped, where the collector read them.
// CHECK: kept across 3 collections, 4000, 3
module child(input logic clk_i, input logic rst_ni, input logic req_i);
  assert property (@(posedge clk_i) disable iff (!rst_ni) req_i |=> !req_i)
    else $error("two requests in a row");
endmodule

module gc_design_root_moved_plane;
  logic clk = 0, reset = 0, req = 0;
  logic [7:0] count = 0;
  logic [63:0] storage[1 << 20];
  string kept, text;

  always #5 clk = ~clk;
  always_ff @(posedge clk) begin
    req <= ~req;
    count <= count + 8'd1;
    storage[count] <= {56'd0, count};
  end
  child checks(.clk_i(clk), .rst_ni(reset), .req_i(req));

  initial begin
    kept = $sformatf("kept across %0d collections", 3);
    #1 reset = 1;
    for (int i = 0; i < 40000; ++i) begin
      text = $sformatf("%4000d", i);
      if (i % 100 == 0) @(negedge clk);
    end
    $display("%s, %0d, %0d", kept, text.len(), storage[3]);
    $finish;
  end
endmodule
