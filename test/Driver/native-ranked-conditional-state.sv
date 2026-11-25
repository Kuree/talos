// RUN: talos -O3 --native-scheduler=auto --vpi=off %s -o %t
// RUN: %t | FileCheck %s
// RUN: %t --execution-tier=bytecode | FileCheck %s

// A clear, X, or Z enable leaves every lane's stored value alone. Waking an
// independent combinational consumer must still expose both stored planes.
module native_ranked_conditional_state;
  bit clk;
  logic enable;
  logic [3:0] data;
  logic [3:0] lane [4];
  bit [3:0] select_lane;
  wire [3:0] visible [4];

  for (genvar i = 0; i < 4; ++i) begin
    always_ff @(posedge clk)
      if (enable)
        lane[i] <= data;
    assign visible[i] = select_lane[i] ? lane[i] : 4'b0;
  end

  task automatic step(input logic en, input logic [3:0] payload,
                      input bit [3:0] mask, input logic [3:0] expected);
    enable = en;
    data = payload;
    select_lane = mask;
    #1 clk = 1;
    #1;
    for (int i = 0; i < 4; ++i)
      if (visible[i] !== (mask[i] ? expected : 4'b0))
        $fatal(1, "lane %0d value %b", i, visible[i]);
    clk = 0;
    #1;
  endtask

  initial begin
    step(1, 4'b10xz, 4'b0110, 4'b10xz);
    step(0, 4'b0011, 4'b1101, 4'b10xz);
    step(1'bx, 4'b1111, 4'b1011, 4'b10xz);
    step(1'bz, 4'b0101, 4'b1111, 4'b10xz);
    step(1, 4'b0011, 4'b1111, 4'b0011);
    $display("conditional state passed");
    $finish;
  end
endmodule
// CHECK: conditional state passed
