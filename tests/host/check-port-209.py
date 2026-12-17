#!/usr/bin/env python3
"""Exercise the actual overlay math and the app side of the tunnel handoff."""
from pathlib import Path
import subprocess
import tempfile

app = Path(__file__).resolve().parents[2] / 'app/Madeira'
memory = (app / 'FPSOverlay.swift').read_text().split('private struct AppMemorySample {', 1)[1].split('\n}', 1)[0]
tunnel = (app / 'JITNetwork.swift').read_text().split('enum WireGuardLoopback {', 1)[1].split('\n}', 1)[0]
source = '''import Foundation
struct AppMemorySample {
''' + memory + '''
}
func sample(_ mb: UInt64) -> AppMemorySample {
    AppMemorySample(footprint: 3000 << 20, available: mb << 20)
}
precondition(sample(0).critical && sample(0).label == "3000/—MB")
precondition(sample(128).critical && !sample(129).critical)
precondition(sample(384).low && !sample(385).low)
precondition(sample(5192).label == "3000/8192MB")
precondition(AppMemorySample(footprint: 1572864, available: 524288).label == "1/2MB")

class LogStore {
    static let shared = LogStore()
    func log(_ text: String) {}
}
var starts = 0, active = false
func madeira_wg_loopback_running() -> Int { active ? 1 : 0 }
func madeira_wg_loopback_start(_ bind: String) -> Int { starts += 1; active = true; return 0 }
func madeira_wg_loopback_stop() { active = false }
func madeira_wg_loopback_peer(_ peer: UnsafeMutablePointer<CChar>, _ size: Int) -> Int { 0 }
enum WireGuardLoopback {
''' + tunnel + '''
}
precondition(WireGuardLoopback.ensure() && WireGuardLoopback.ensure() && starts == 1)
precondition(WireGuardLoopback.handOff() == "")
precondition(!active && !WireGuardLoopback.ensure() && starts == 1)
precondition(WireGuardLoopback.handOff() == nil)
WireGuardLoopback.resumeAfterHelper()
precondition(active && starts == 2)
'''
with tempfile.TemporaryDirectory() as folder:
    swift = Path(folder) / 'main.swift'
    swift.write_text(source)
    subprocess.run(['swiftc', '-swift-version', '5', str(swift), '-o', str(swift.with_suffix(''))], check=True)
    subprocess.run([str(swift.with_suffix(''))], check=True)
