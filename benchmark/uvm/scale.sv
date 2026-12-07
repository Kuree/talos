// Class-heavy UVM throughput: four agents each drive 2,500 sequence items
// through a sequencer, a driver, a monitor and a scoreboard on a clocked bus.
// The report phase checks the hierarchy, transaction count and checksum.
`timescale 1ns/1ps
`include "uvm_macros.svh"
interface readiness_bus(input bit clk);
  bit valid, write_enable;
  bit [7:0] data_in;
  logic [7:0] q = 0;
  always @(posedge clk)
    if (valid && write_enable) q <= data_in;
endinterface
package scale_pkg;
  import uvm_pkg::*;

  localparam int AGENTS = 4;
  localparam int ITEMS_PER_AGENT = 2500;

  function automatic bit [7:0] payload(int agent_number, int item_number);
    return 8'(agent_number * 53 + item_number * 7);
  endfunction

  class scale_item extends uvm_sequence_item;
    bit [7:0] data;
    function new(); super.new("item"); endfunction
  endclass

  class scale_sequence extends uvm_sequence#(scale_item);
    int agent_number;
    function new(int agent_number);
      super.new("scale_sequence");
      this.agent_number = agent_number;
    endfunction

    task body();
      for (int i = 0; i < ITEMS_PER_AGENT; i++) begin
        scale_item item = new;
        start_item(item);
        item.data = payload(agent_number, i);
        finish_item(item);
      end
    endtask
  endclass

  class scale_driver extends uvm_driver#(scale_item);
    virtual readiness_bus vif;
    function new(string name, uvm_component parent); super.new(name, parent); endfunction

    task run_phase(uvm_phase phase);
      forever begin
        scale_item item;
        seq_item_port.get_next_item(item);
        @(negedge vif.clk);
        vif.valid = 1;
        vif.write_enable = 1;
        vif.data_in = item.data;
        @(posedge vif.clk);
        #1ns;
        vif.valid = 0;
        seq_item_port.item_done();
      end
    endtask
  endclass

  class scale_monitor extends uvm_monitor;
    virtual readiness_bus vif;
    uvm_analysis_port#(logic [7:0]) samples;

    function new(string name, uvm_component parent);
      super.new(name, parent);
      samples = new("samples", this);
    endfunction

    task run_phase(uvm_phase phase);
      forever begin
        @(posedge vif.clk);
        if (vif.valid) begin
          #1ns;
          samples.write(vif.q);
        end
      end
    endtask
  endclass

  class scale_scoreboard extends uvm_subscriber#(logic [7:0]);
    int count, checksum, agent_number;
    function new(string name, uvm_component parent); super.new(name, parent); endfunction

    function void write(logic [7:0] t);
      if (t !== payload(agent_number, count))
        $fatal(1, "agent=%0d transaction=%0d observed=%h expected=%h",
               agent_number, count, t, payload(agent_number, count));
      checksum += int'(t);
      count++;
    endfunction

    function void check_phase(uvm_phase phase);
      if (count != ITEMS_PER_AGENT)
        $fatal(1, "agent %0d received %0d samples", agent_number, count);
      $display("TRACE scale agent=%0d count=%0d checksum=%0d", agent_number, count, checksum);
    endfunction
  endclass

  class scale_agent extends uvm_agent;
    scale_driver driver;
    scale_monitor monitor;
    scale_scoreboard scoreboard;
    uvm_sequencer#(scale_item) sequencer;
    int agent_number;
    function new(string name, uvm_component parent, int agent_number);
      super.new(name, parent);
      this.agent_number = agent_number;
    endfunction

    function void build_phase(uvm_phase phase);
      virtual readiness_bus vif;
      super.build_phase(phase);
      if (!uvm_config_db#(virtual readiness_bus)::get(this, "", "vif", vif))
        $fatal(1, "missing virtual interface for %s", get_full_name());
      driver = new("driver", this);
      monitor = new("monitor", this);
      scoreboard = new("scoreboard", this);
      sequencer = new("sequencer", this);
      driver.vif = vif;
      monitor.vif = vif;
      scoreboard.agent_number = agent_number;
    endfunction

    function void connect_phase(uvm_phase phase);
      driver.seq_item_port.connect(sequencer.seq_item_export);
      monitor.samples.connect(scoreboard.analysis_export);
    endfunction
  endclass

  class scale_env extends uvm_env;
    scale_agent agents[AGENTS];
    function new(string name, uvm_component parent); super.new(name, parent); endfunction

    function void build_phase(uvm_phase phase);
      super.build_phase(phase);
      foreach (agents[i])
        agents[i] = new($sformatf("agent%0d", i), this, i);
    endfunction

    task run_agent(int i);
      scale_sequence seq = new(i);
      seq.start(agents[i].sequencer);
    endtask
  endclass

  class scale_test extends uvm_test;
    `uvm_component_utils(scale_test)
    scale_env env;
    function new(string name, uvm_component parent); super.new(name, parent); endfunction

    function void build_phase(uvm_phase phase);
      super.build_phase(phase);
      env = new("env", this);
    endfunction

    task run_phase(uvm_phase phase);
      phase.raise_objection(this);
      fork
        env.run_agent(0);
        env.run_agent(1);
        env.run_agent(2);
        env.run_agent(3);
      join
      #1ns;
      phase.drop_objection(this);
    endtask

    function int count_components(uvm_component parent);
      uvm_component children[$];
      int count = 1;
      parent.get_children(children);
      foreach (children[i])
        count += count_components(children[i]);
      return count;
    endfunction

    function void report_phase(uvm_phase phase);
      int hierarchy_components = count_components(this);
      int testbench_components = 1 + get_num_children() + env.get_num_children();
      int count, checksum;
      const int expected_checksum = 1274784;
      const int library_components_per_agent = 17;
      foreach (env.agents[i]) begin
        testbench_components += env.agents[i].get_num_children();
        count += env.agents[i].scoreboard.count;
        checksum += env.agents[i].scoreboard.checksum;
      end
      if (testbench_components != 2 + AGENTS * 5 ||
          hierarchy_components != testbench_components + AGENTS * library_components_per_agent ||
          count != AGENTS * ITEMS_PER_AGENT ||
          checksum != expected_checksum)
        $fatal(1, "scale testbench=%0d hierarchy=%0d transactions=%0d checksum=%0d",
               testbench_components, hierarchy_components, count, checksum);
      $display("RESULT scale components=%0d hierarchy=%0d agents=%0d transactions=%0d checksum=%0d",
               testbench_components, hierarchy_components, AGENTS, count, checksum);
    endfunction
  endclass
endpackage

module talos_uvm_scale_top;
  import uvm_pkg::*;
  import scale_pkg::*;
  bit clk;
  always #5ns clk = !clk;
  readiness_bus dut[4](clk);
  initial begin
    uvm_config_db#(virtual readiness_bus)::set(null, "uvm_test_top.env.agent0", "vif", dut[0]);
    uvm_config_db#(virtual readiness_bus)::set(null, "uvm_test_top.env.agent1", "vif", dut[1]);
    uvm_config_db#(virtual readiness_bus)::set(null, "uvm_test_top.env.agent2", "vif", dut[2]);
    uvm_config_db#(virtual readiness_bus)::set(null, "uvm_test_top.env.agent3", "vif", dut[3]);
    run_test("scale_test");
  end
endmodule
