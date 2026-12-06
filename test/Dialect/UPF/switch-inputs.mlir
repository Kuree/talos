// RUN: talos-opt %s --split-input-file --verify-diagnostics -o %t
// RUN: talos-opt %t --split-input-file | FileCheck %s

// IEEE 1801-2018 6.22 (upf.txt:7471-7477): each driving state selects
// one input port in the switch's supply map.
#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @a names ["/top/a"] writable = true
  upf.supply @b names ["/top/b"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // CHECK: upf.domain @PD elements [] power @out on [#upf.state<name = "ON"
  // CHECK-SAME: inputPort = "B"
  // CHECK-SAME: input = @b, switch_inputs = {A = @a, B = @b}
  upf.domain @PD elements [] power @out on [
    #upf.state<name = "ON", condition = #enable, inputPort = "B">
  ] <{input = @b, switch_inputs = {A = @a, B = @b}}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @a names ["/top/a"] writable = true
  upf.supply @b names ["/top/b"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{on/partial state must select a declared switch input}}
  upf.domain @PD elements [] power @out on [
    #upf.state<name = "ON", condition = #enable>
  ] <{input = @b, switch_inputs = {A = @a, B = @b}}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @b names ["/top/b"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{references an unknown switch input supply root}}
  upf.domain @PD elements [] power @out on [
    #upf.state<name = "ON", condition = #enable, inputPort = "B">
  ] <{input = @b, switch_inputs = {A = @missing, B = @b}}>
}

// -----

module {
  upf.supply @a names ["/top/a"] writable = true
  upf.supply @b names ["/top/b"] writable = true
  upf.supply @outside names ["/top/outside"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{multiple switch inputs must include the input supply root}}
  upf.domain @PD elements [] power @out on [] <{input = @outside, switch_inputs = {A = @a, B = @b}}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @a names ["/top/a"] writable = true
  upf.supply @b names ["/top/b"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{off state cannot select a switch input}}
  upf.domain @PD elements [] power @out on [] <{input = @a, off = #upf.state<name = "OFF", condition = #enable, inputPort = "B">, switch_inputs = {A = @a, B = @b}}>
}

// -----

#enable = #upf.expression<[#upf.token<opcode = control, control = "top.en">]>
module {
  upf.supply @a names ["/top/a"] writable = true
  upf.supply @b names ["/top/b"] writable = true
  upf.supply @out names ["/top/out"] writable = false
  // expected-error @+1 {{error state cannot select a switch input}}
  upf.domain @PD elements [] power @out on [] <{input = @a, errors = [#upf.state<name = "ERROR", condition = #enable, inputPort = "B">], switch_inputs = {A = @a, B = @b}}>
}
