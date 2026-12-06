// RUN: talos-opt %s --split-input-file --verify-diagnostics -o %t
// RUN: talos-opt %t --split-input-file | FileCheck %s

// IEEE 1801-2018 6.22 (upf.txt:7530-7553) records the auxiliary supply and
// distinguishes integer tick delays from durations with units.
#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  upf.supply_set @AON functions {power = @rail, ground = @rail, nwell = @rail, pwell = @rail, deepnwell = @rail, deeppwell = @rail} required ["power", "ground"]
  // CHECK: upf.domain @PD elements [] power @out on []
  // CHECK-SAME: acknowledgments = [#upf.acknowledgment<name = "ACK"
  // CHECK-SAME: target = "top.ack", delayTicks = 4 : i64
  // CHECK-SAME: switch_supply = @AON
  upf.domain @PD elements [] power @out on [] <{input = @rail, switch_supply = @AON, acknowledgments = [#upf.acknowledgment<name = "ACK", expression = #enable, target = "top.ack", delayTicks = 4 : i64>]}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{switch acknowledgment ports require a supply set}}
  upf.domain @PD elements [] power @out on [] <{input = @rail, acknowledgments = [#upf.acknowledgment<name = "ACK", expression = #enable>]}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  upf.supply_set @AON functions {power = @rail, ground = @rail, nwell = @rail, pwell = @rail, deepnwell = @rail, deeppwell = @rail} required ["power", "ground"]
  // expected-error @+1 {{acknowledgment delay must use ticks or time units}}
  upf.domain @PD elements [] power @out on [] <{input = @rail, switch_supply = @AON, acknowledgments = [#upf.acknowledgment<name = "ACK", expression = #enable, delayTicks = 4 : i64, delayFemtoseconds = 4.0 : f64>]}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{acknowledgment requires a name and a Boolean value}}
  upf.domain @PD elements [] power @out on [] <{input = @rail, acknowledgments = [#upf.acknowledgment<name = "", expression = #enable>]}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{acknowledgment target must be a nonempty path}}
  upf.domain @PD elements [] power @out on [] <{input = @rail, acknowledgments = [#upf.acknowledgment<name = "ACK", expression = #enable, target = "">]}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{acknowledgment tick delay must be nonnegative i64}}
  upf.domain @PD elements [] power @out on [] <{input = @rail, acknowledgments = [#upf.acknowledgment<name = "ACK", expression = #enable, delayTicks = -1 : i64>]}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{acknowledgment time delay must be finite and nonnegative}}
  upf.domain @PD elements [] power @out on [] <{input = @rail, acknowledgments = [#upf.acknowledgment<name = "ACK", expression = #enable, delayFemtoseconds = -1.0 : f64>]}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
#ack = #upf.acknowledgment<name = "ACK", expression = #enable>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  upf.supply_set @AON functions {power = @rail, ground = @rail, nwell = @rail, pwell = @rail, deepnwell = @rail, deeppwell = @rail} required ["power", "ground"]
  // expected-error @+1 {{duplicate switch acknowledgment port}}
  upf.domain @PD elements [] power @out on [] <{input = @rail, switch_supply = @AON, acknowledgments = [#ack, #ack]}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{switch references an unknown auxiliary supply set}}
  upf.domain @PD elements [] power @out on [] <{input = @rail, switch_supply = @missing, acknowledgments = [#upf.acknowledgment<name = "ACK", expression = #enable>]}>
}
