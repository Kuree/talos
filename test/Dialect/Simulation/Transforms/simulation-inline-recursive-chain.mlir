// RUN: talos-opt %s --verify-diagnostics --pass-pipeline='builtin.module(simulation.design(talos-sim-inline{opt-level=3 missed-remarks=true}))'

// Each @hub calls the next one and then its @spoke, which calls it back, so all
// of them are recursive (IEEE 1800-2023 13.4.2). The last @hub calls @deep and
// so many functions without calls that the table of calls grows while the walk
// is still inside every @hub.

module {
  simulation.design @calls {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "hub0"
    simulation.func private @hub0(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub1(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke0(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 2 in 0 function hierarchy "spoke0"
    simulation.func private @spoke0(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub0(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 3 in 0 function hierarchy "hub1"
    simulation.func private @hub1(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub2(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke1(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 4 in 0 function hierarchy "spoke1"
    simulation.func private @spoke1(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub1(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 5 in 0 function hierarchy "hub2"
    simulation.func private @hub2(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub3(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke2(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 6 in 0 function hierarchy "spoke2"
    simulation.func private @spoke2(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 6 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub2(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 7 in 0 function hierarchy "hub3"
    simulation.func private @hub3(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 7 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub4(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke3(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 8 in 0 function hierarchy "spoke3"
    simulation.func private @spoke3(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 8 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub3(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 9 in 0 function hierarchy "hub4"
    simulation.func private @hub4(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 9 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub5(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke4(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 10 in 0 function hierarchy "spoke4"
    simulation.func private @spoke4(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 10 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub4(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 11 in 0 function hierarchy "hub5"
    simulation.func private @hub5(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 11 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub6(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke5(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 12 in 0 function hierarchy "spoke5"
    simulation.func private @spoke5(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 12 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub5(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 13 in 0 function hierarchy "hub6"
    simulation.func private @hub6(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 13 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub7(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke6(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 14 in 0 function hierarchy "spoke6"
    simulation.func private @spoke6(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 14 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub6(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 15 in 0 function hierarchy "hub7"
    simulation.func private @hub7(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 15 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub8(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke7(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 16 in 0 function hierarchy "spoke7"
    simulation.func private @spoke7(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 16 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub7(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 17 in 0 function hierarchy "hub8"
    simulation.func private @hub8(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 17 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub9(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke8(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 18 in 0 function hierarchy "spoke8"
    simulation.func private @spoke8(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 18 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub8(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 19 in 0 function hierarchy "hub9"
    simulation.func private @hub9(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 19 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub10(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke9(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 20 in 0 function hierarchy "spoke9"
    simulation.func private @spoke9(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 20 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub9(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 21 in 0 function hierarchy "hub10"
    simulation.func private @hub10(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 21 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub11(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke10(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 22 in 0 function hierarchy "spoke10"
    simulation.func private @spoke10(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 22 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub10(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 23 in 0 function hierarchy "hub11"
    simulation.func private @hub11(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 23 : i64, entry_kind = 8 : i32}> {
      simulation.call @deep(%c) : (!simulation.context) -> ()
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @spoke11(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 24 in 0 function hierarchy "spoke11"
    simulation.func private @spoke11(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 24 : i64, entry_kind = 8 : i32}> {
      // expected-remark@+1 {{call is in a recursive SCC}}
      simulation.call @hub11(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 25 in 0 function hierarchy "deep"
    simulation.func private @deep(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 25 : i64, entry_kind = 8 : i32}> {
      simulation.call @leaf0(%c) : (!simulation.context) -> ()
      simulation.call @leaf1(%c) : (!simulation.context) -> ()
      simulation.call @leaf2(%c) : (!simulation.context) -> ()
      simulation.call @leaf3(%c) : (!simulation.context) -> ()
      simulation.call @leaf4(%c) : (!simulation.context) -> ()
      simulation.call @leaf5(%c) : (!simulation.context) -> ()
      simulation.call @leaf6(%c) : (!simulation.context) -> ()
      simulation.call @leaf7(%c) : (!simulation.context) -> ()
      simulation.call @leaf8(%c) : (!simulation.context) -> ()
      simulation.call @leaf9(%c) : (!simulation.context) -> ()
      simulation.call @leaf10(%c) : (!simulation.context) -> ()
      simulation.call @leaf11(%c) : (!simulation.context) -> ()
      simulation.call @leaf12(%c) : (!simulation.context) -> ()
      simulation.call @leaf13(%c) : (!simulation.context) -> ()
      simulation.call @leaf14(%c) : (!simulation.context) -> ()
      simulation.call @leaf15(%c) : (!simulation.context) -> ()
      simulation.call @leaf16(%c) : (!simulation.context) -> ()
      simulation.call @leaf17(%c) : (!simulation.context) -> ()
      simulation.call @leaf18(%c) : (!simulation.context) -> ()
      simulation.call @leaf19(%c) : (!simulation.context) -> ()
      simulation.call @leaf20(%c) : (!simulation.context) -> ()
      simulation.call @leaf21(%c) : (!simulation.context) -> ()
      simulation.call @leaf22(%c) : (!simulation.context) -> ()
      simulation.call @leaf23(%c) : (!simulation.context) -> ()
      simulation.call @leaf24(%c) : (!simulation.context) -> ()
      simulation.call @leaf25(%c) : (!simulation.context) -> ()
      simulation.call @leaf26(%c) : (!simulation.context) -> ()
      simulation.call @leaf27(%c) : (!simulation.context) -> ()
      simulation.call @leaf28(%c) : (!simulation.context) -> ()
      simulation.call @leaf29(%c) : (!simulation.context) -> ()
      simulation.call @leaf30(%c) : (!simulation.context) -> ()
      simulation.call @leaf31(%c) : (!simulation.context) -> ()
      simulation.call @leaf32(%c) : (!simulation.context) -> ()
      simulation.call @leaf33(%c) : (!simulation.context) -> ()
      simulation.call @leaf34(%c) : (!simulation.context) -> ()
      simulation.call @leaf35(%c) : (!simulation.context) -> ()
      simulation.call @leaf36(%c) : (!simulation.context) -> ()
      simulation.call @leaf37(%c) : (!simulation.context) -> ()
      simulation.call @leaf38(%c) : (!simulation.context) -> ()
      simulation.call @leaf39(%c) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 26 in 0 function hierarchy "leaf0"
    simulation.func private @leaf0(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 26 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 27 in 0 function hierarchy "leaf1"
    simulation.func private @leaf1(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 27 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 28 in 0 function hierarchy "leaf2"
    simulation.func private @leaf2(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 28 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 29 in 0 function hierarchy "leaf3"
    simulation.func private @leaf3(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 29 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 30 in 0 function hierarchy "leaf4"
    simulation.func private @leaf4(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 30 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 31 in 0 function hierarchy "leaf5"
    simulation.func private @leaf5(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 31 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 32 in 0 function hierarchy "leaf6"
    simulation.func private @leaf6(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 32 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 33 in 0 function hierarchy "leaf7"
    simulation.func private @leaf7(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 33 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 34 in 0 function hierarchy "leaf8"
    simulation.func private @leaf8(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 34 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 35 in 0 function hierarchy "leaf9"
    simulation.func private @leaf9(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 35 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 36 in 0 function hierarchy "leaf10"
    simulation.func private @leaf10(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 36 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 37 in 0 function hierarchy "leaf11"
    simulation.func private @leaf11(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 37 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 38 in 0 function hierarchy "leaf12"
    simulation.func private @leaf12(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 38 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 39 in 0 function hierarchy "leaf13"
    simulation.func private @leaf13(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 39 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 40 in 0 function hierarchy "leaf14"
    simulation.func private @leaf14(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 40 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 41 in 0 function hierarchy "leaf15"
    simulation.func private @leaf15(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 41 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 42 in 0 function hierarchy "leaf16"
    simulation.func private @leaf16(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 42 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 43 in 0 function hierarchy "leaf17"
    simulation.func private @leaf17(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 43 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 44 in 0 function hierarchy "leaf18"
    simulation.func private @leaf18(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 44 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 45 in 0 function hierarchy "leaf19"
    simulation.func private @leaf19(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 45 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 46 in 0 function hierarchy "leaf20"
    simulation.func private @leaf20(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 46 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 47 in 0 function hierarchy "leaf21"
    simulation.func private @leaf21(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 47 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 48 in 0 function hierarchy "leaf22"
    simulation.func private @leaf22(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 48 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 49 in 0 function hierarchy "leaf23"
    simulation.func private @leaf23(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 49 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 50 in 0 function hierarchy "leaf24"
    simulation.func private @leaf24(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 50 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 51 in 0 function hierarchy "leaf25"
    simulation.func private @leaf25(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 51 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 52 in 0 function hierarchy "leaf26"
    simulation.func private @leaf26(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 52 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 53 in 0 function hierarchy "leaf27"
    simulation.func private @leaf27(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 53 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 54 in 0 function hierarchy "leaf28"
    simulation.func private @leaf28(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 54 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 55 in 0 function hierarchy "leaf29"
    simulation.func private @leaf29(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 55 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 56 in 0 function hierarchy "leaf30"
    simulation.func private @leaf30(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 56 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 57 in 0 function hierarchy "leaf31"
    simulation.func private @leaf31(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 57 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 58 in 0 function hierarchy "leaf32"
    simulation.func private @leaf32(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 58 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 59 in 0 function hierarchy "leaf33"
    simulation.func private @leaf33(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 59 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 60 in 0 function hierarchy "leaf34"
    simulation.func private @leaf34(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 60 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 61 in 0 function hierarchy "leaf35"
    simulation.func private @leaf35(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 61 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 62 in 0 function hierarchy "leaf36"
    simulation.func private @leaf36(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 62 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 63 in 0 function hierarchy "leaf37"
    simulation.func private @leaf37(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 63 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 64 in 0 function hierarchy "leaf38"
    simulation.func private @leaf38(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 64 : i64, entry_kind = 8 : i32}> { simulation.return }
    simulation.code_unit.decl 65 in 0 function hierarchy "leaf39"
    simulation.func private @leaf39(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 65 : i64, entry_kind = 8 : i32}> { simulation.return }
  }
}
