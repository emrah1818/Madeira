import SwiftUI
import UIKit

@MainActor
private final class N2Session: ObservableObject {
    static let shared = N2Session()
    @Published var report = ""
    @Published var running = false
    private var worker: Task<String,Never>?

    func start() {
        guard worker == nil else { return }
        running = true
        report = ""
        let job = Task.detached(priority: .userInitiated) { await MadeiraN2.run() }
        worker = job
        Task {
            report = await job.value
            worker = nil
            running = false
        }
    }

    func stop() { worker?.cancel() }
}

@MainActor
struct MadeiraN2View: View {
    @ObservedObject private var session = N2Session.shared
    @Environment(\.scenePhase) private var phase

    var body: some View {
        Form {
            Section {
                Text("Synthetischer 2×-Test ohne Spiel. Bitte Madeira im Vordergrund lassen. Die Messung kann das iPad erwärmen.")
                if session.running {
                    ProgressView("Benchmark läuft …")
                    Button("Abbrechen") { session.stop() }
                } else {
                    Button("Test starten") { session.start() }
                        .disabled(phase != .active)
                }
            }
            if !session.report.isEmpty {
                Section("Ergebnis") {
                    Text(verbatim: session.report).font(.system(.footnote, design: .monospaced))
                        .textSelection(.enabled)
                    ShareLink(item: session.report) { Label("Bericht teilen", systemImage: "square.and.arrow.up") }
                }
            }
            Section("Auswertung") {
                Text("p50 ist der Median, p95 zeigt langsamere Durchläufe. IN und OUT sind Kopierzeiten. RUN enthält die Modellberechnung. RAM zeigt die höchste gemessene Änderung je Test.")
                Text("Der Plan zeigt bevorzugte Recheneinheiten. Die tatsächliche Auslastung der Neural Engine ist unbekannt. PSNR bewertet nur das Testmuster.")
            }
        }
        .navigationTitle("Neural Engine · N2")
        .onDisappear { session.stop() }
        .onChange(of: phase) { _, value in if value != .active { session.stop() } }
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.didReceiveMemoryWarningNotification)) { _ in
            session.stop()
        }
    }
}
