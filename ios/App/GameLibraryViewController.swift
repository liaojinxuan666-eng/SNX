import UIKit
import UniformTypeIdentifiers

final class GameLibraryViewController: UIViewController, UITableViewDataSource, UITableViewDelegate, UIDocumentPickerDelegate {
    private let tableView = UITableView(frame: .zero, style: .insetGrouped)
    private let statusBanner = UILabel()
    private var gameFiles: [URL] = []

    private var gamesDirectory: URL {
        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
        let dir = docs.appendingPathComponent("Games", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    override func viewDidLoad() {
        super.viewDidLoad()
        title = "SwitchNCE"
        view.backgroundColor = UIColor(red: 0.06, green: 0.06, blue: 0.08, alpha: 1.0)

        navigationItem.rightBarButtonItem = UIBarButtonItem(
            barButtonSystemItem: .add,
            target: self,
            action: #selector(importGameTapped)
        )

        configureStatusBanner()
        configureTableView()
        reloadLibrary()
    }

    override func viewWillAppear(_ animated: Bool) {
        super.viewWillAppear(animated)
        refreshRuntimeStatus()
    }

    private func configureStatusBanner() {
        statusBanner.translatesAutoresizingMaskIntoConstraints = false
        statusBanner.font = UIFont.monospacedSystemFont(ofSize: 12, weight: .semibold)
        statusBanner.textColor = UIColor(white: 0.92, alpha: 1.0)
        statusBanner.backgroundColor = UIColor(red: 0.12, green: 0.13, blue: 0.17, alpha: 1.0)
        statusBanner.layer.cornerRadius = 10
        statusBanner.layer.masksToBounds = true
        statusBanner.textAlignment = .center
        statusBanner.numberOfLines = 2
        view.addSubview(statusBanner)
    }

    private func configureTableView() {
        tableView.translatesAutoresizingMaskIntoConstraints = false
        tableView.backgroundColor = .clear
        tableView.dataSource = self
        tableView.delegate = self
        tableView.register(UITableViewCell.self, forCellReuseIdentifier: "GameCell")
        view.addSubview(tableView)

        let safe = view.safeAreaLayoutGuide
        NSLayoutConstraint.activate([
            statusBanner.topAnchor.constraint(equalTo: safe.topAnchor, constant: 8),
            statusBanner.leadingAnchor.constraint(equalTo: safe.leadingAnchor, constant: 16),
            statusBanner.trailingAnchor.constraint(equalTo: safe.trailingAnchor, constant: -16),
            statusBanner.heightAnchor.constraint(greaterThanOrEqualToConstant: 44),

            tableView.topAnchor.constraint(equalTo: statusBanner.bottomAnchor, constant: 8),
            tableView.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            tableView.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            tableView.bottomAnchor.constraint(equalTo: view.bottomAnchor),
        ])
    }

    private func refreshRuntimeStatus() {
        let st = SwitchNCEEngine.probeRuntimeEnvironment()
        let jitBadge = st.jitEnabled ? "JIT: ACTIVE" : "JIT: OFF (Enable via StikDebug/TrollStore)"
        statusBanner.text = "\(jitBadge)\nVulkan ICD: \(st.vulkanIcdName) • RAM: \(st.residentMemoryMB) MB"
    }

    private func reloadLibrary() {
        let fm = FileManager.default
        let items = (try? fm.contentsOfDirectory(at: gamesDirectory, includingPropertiesForKeys: nil)) ?? []
        gameFiles = items
            .filter { ["nso", "nro", "nsp", "xci"].contains($0.pathExtension.lowercased()) }
            .sorted { $0.lastPathComponent.localizedCaseInsensitiveCompare($1.lastPathComponent) == .orderedAscending }
        tableView.reloadData()
    }

    @objc private func importGameTapped() {
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: [UTType.data], asCopy: true)
        picker.delegate = self
        picker.allowsMultipleSelection = true
        present(picker, animated: true)
    }

    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        let fm = FileManager.default
        for src in urls {
            let dst = gamesDirectory.appendingPathComponent(src.lastPathComponent)
            try? fm.removeItem(at: dst)
            try? fm.copyItem(at: src, to: dst)
        }
        reloadLibrary()
    }

    func tableView(_ tableView: UITableView, numberOfRowsInSection section: Int) -> Int {
        max(gameFiles.count, 1)
    }

    func tableView(_ tableView: UITableView, cellForRowAt indexPath: IndexPath) -> UITableViewCell {
        let cell = tableView.dequeueReusableCell(withIdentifier: "GameCell", for: indexPath)
        cell.backgroundColor = UIColor(red: 0.11, green: 0.11, blue: 0.14, alpha: 1.0)
        cell.textLabel?.textColor = .white
        if gameFiles.isEmpty {
            cell.textLabel?.text = "Tap + to import .nso / .nro binaries into Documents/Games"
            cell.textLabel?.textColor = UIColor(white: 0.6, alpha: 1.0)
            cell.accessoryType = .none
        } else {
            cell.textLabel?.text = gameFiles[indexPath.row].lastPathComponent
            cell.accessoryType = .disclosureIndicator
        }
        return cell
    }

    func tableView(_ tableView: UITableView, didSelectRowAt indexPath: IndexPath) {
        tableView.deselectRow(at: indexPath, animated: true)
        guard !gameFiles.isEmpty else { return }
        let emuVC = EmulatorViewController(gameURL: gameFiles[indexPath.row])
        emuVC.modalPresentationStyle = .fullScreen
        present(emuVC, animated: true)
    }
}
