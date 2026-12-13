import GameController
import QuartzCore
import UIKit

final class VulkanHostView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
}

enum EmulatorLaunchMode {
    case game(URL)
    case vkSmokeTest
    case nceDemo
}

final class EmulatorViewController: UIViewController {
    private let mode: EmulatorLaunchMode
    private let engine = SwitchNCEEngine()
    private let hostView = VulkanHostView()
    private let controllerOverlay = VirtualControllerView()
    private let hudLabel = UILabel()
    private var displayLink: CADisplayLink?
    private var frameCounter = 0
    private var lastFpsTimestamp: CFTimeInterval = 0

    init(mode: EmulatorLaunchMode) {
        self.mode = mode
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override var prefersStatusBarHidden: Bool { true }
    override var prefersHomeIndicatorAutoHidden: Bool { true }

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .black

        hostView.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(hostView)

        controllerOverlay.translatesAutoresizingMaskIntoConstraints = false
        controllerOverlay.onButtonsChanged = { [weak self] mask in
            self?.engine.updateHidButtons(mask)
        }
        view.addSubview(controllerOverlay)

        hudLabel.translatesAutoresizingMaskIntoConstraints = false
        hudLabel.font = .monospacedSystemFont(ofSize: 11, weight: .bold)
        hudLabel.textColor = UIColor(red: 0.35, green: 0.95, blue: 0.55, alpha: 1.0)
        hudLabel.backgroundColor = UIColor(white: 0.0, alpha: 0.55)
        hudLabel.layer.cornerRadius = 8
        hudLabel.layer.masksToBounds = true
        hudLabel.textAlignment = .center
        hudLabel.numberOfLines = 0
        view.addSubview(hudLabel)

        let exitBtn = UIButton(type: .system)
        exitBtn.translatesAutoresizingMaskIntoConstraints = false
        exitBtn.setTitle("Exit", for: .normal)
        exitBtn.setTitleColor(.white, for: .normal)
        exitBtn.backgroundColor = UIColor(white: 0.15, alpha: 0.75)
        exitBtn.layer.cornerRadius = 8
        exitBtn.addTarget(self, action: #selector(exitTapped), for: .touchUpInside)
        view.addSubview(exitBtn)

        let safe = view.safeAreaLayoutGuide
        NSLayoutConstraint.activate([
            hostView.topAnchor.constraint(equalTo: view.topAnchor),
            hostView.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            hostView.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            hostView.trailingAnchor.constraint(equalTo: view.trailingAnchor),

            controllerOverlay.topAnchor.constraint(equalTo: view.topAnchor),
            controllerOverlay.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            controllerOverlay.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            controllerOverlay.trailingAnchor.constraint(equalTo: view.trailingAnchor),

            hudLabel.topAnchor.constraint(equalTo: safe.topAnchor, constant: 8),
            hudLabel.leadingAnchor.constraint(equalTo: safe.leadingAnchor, constant: 12),
            hudLabel.trailingAnchor.constraint(equalTo: exitBtn.leadingAnchor, constant: -8),
            hudLabel.heightAnchor.constraint(greaterThanOrEqualToConstant: 26),

            exitBtn.topAnchor.constraint(equalTo: safe.topAnchor, constant: 8),
            exitBtn.trailingAnchor.constraint(equalTo: safe.trailingAnchor, constant: -14),
            exitBtn.widthAnchor.constraint(equalToConstant: 56),
            exitBtn.heightAnchor.constraint(equalToConstant: 26),
        ])

        setupBluetoothControllers()
    }

    override func viewDidAppear(_ animated: Bool) {
        super.viewDidAppear(animated)
        bootEngine()
    }

    override func viewWillDisappear(_ animated: Bool) {
        super.viewWillDisappear(animated)
        displayLink?.invalidate()
        displayLink = nil
        engine.shutdown()
    }

    override func didReceiveMemoryWarning() {
        super.didReceiveMemoryWarning()
        engine.trimGpuCaches()
    }

    private func bootEngine() {
        let scale = UIScreen.main.scale
        let w = UInt32(max(hostView.bounds.width * scale, 720))
        let h = UInt32(max(hostView.bounds.height * scale, 720))

        do {
            switch mode {
            case .game(let url):
                try engine.bootGame(atPath: url.path, metalLayer: hostView.metalLayer, width: w, height: h)
            case .vkSmokeTest:
                try engine.startVulkanSmokeTest(layer: hostView.metalLayer, width: w, height: h)
            case .nceDemo:
                try engine.startNceDemo(layer: hostView.metalLayer, width: w, height: h)
            }
            hudLabel.text = "  \(engine.gpuBackendSummary)  "
            let link = CADisplayLink(target: self, selector: #selector(onVSync(_:)))
            link.add(to: .main, forMode: .common)
            displayLink = link
        } catch {
            let alert = UIAlertController(
                title: "Boot Failed",
                message: error.localizedDescription,
                preferredStyle: .alert
            )
            alert.addAction(UIAlertAction(title: "Close", style: .default) { [weak self] _ in
                self?.dismiss(animated: true)
            })
            present(alert, animated: true)
        }
    }

    @objc private func onVSync(_ link: CADisplayLink) {
        engine.stepFrame()
        frameCounter += 1
        if lastFpsTimestamp == 0 {
            lastFpsTimestamp = link.timestamp
            return
        }
        let elapsed = link.timestamp - lastFpsTimestamp
        if elapsed >= 1.0 {
            let fps = Int(Double(frameCounter) / elapsed)
            let ram = SwitchNCEEngine.probeRuntimeEnvironment().residentMemoryMB
            hudLabel.text = "  \(fps) FPS • \(ram) MB • \(engine.gpuBackendSummary)  "
            frameCounter = 0
            lastFpsTimestamp = link.timestamp
        }
    }

    @objc private func exitTapped() {
        dismiss(animated: true)
    }

    private func setupBluetoothControllers() {
        NotificationCenter.default.addObserver(
            forName: .GCControllerDidConnect, object: nil, queue: .main
        ) { [weak self] note in
            guard let ctrl = note.object as? GCController,
                  let pad = ctrl.extendedGamepad else { return }
            pad.valueChangedHandler = { [weak self] gp, _ in
                var mask: UInt64 = 0
                if gp.buttonA.isPressed { mask |= (1 << 0) }
                if gp.buttonB.isPressed { mask |= (1 << 1) }
                if gp.buttonX.isPressed { mask |= (1 << 2) }
                if gp.buttonY.isPressed { mask |= (1 << 3) }
                if gp.leftShoulder.isPressed { mask |= (1 << 6) }
                if gp.rightShoulder.isPressed { mask |= (1 << 7) }
                if gp.dpad.left.isPressed { mask |= (1 << 12) }
                if gp.dpad.up.isPressed { mask |= (1 << 13) }
                if gp.dpad.right.isPressed { mask |= (1 << 14) }
                if gp.dpad.down.isPressed { mask |= (1 << 15) }
                self?.engine.updateHidButtons(mask)
            }
        }
    }
}
