import GameController
import QuartzCore
import UIKit

final class VulkanHostView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
}

final class EmulatorViewController: UIViewController {
    private let gameURL: URL?
    private let engine = SwitchNCEEngine()
    private let hostView = VulkanHostView()
    private let controllerOverlay = VirtualControllerView()
    private let hudLabel = UILabel()
    private var displayLink: CADisplayLink?
    private var frameCounter = 0
    private var lastFpsTimestamp: CFTimeInterval = 0

    init(gameURL: URL?) {
        self.gameURL = gameURL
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

    private func bootEngine() {
        let scale = UIScreen.main.scale
        let w = UInt32(max(hostView.bounds.width * scale, 1280))
        let h = UInt32(max(hostView.bounds.height * scale, 720))

        do {
            if let url = gameURL {
                try engine.bootGame(atPath: url.path, metalLayer: hostView.metalLayer, width: w, height: h)
            } else {
                try engine.startVulkanSmokeTest(withMetalLayer: hostView.metalLayer, width: w, height: h)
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
        if lastFpsTimestamp == 0 { lastFpsTimestamp = link.timestamp }
        let dt = link.timestamp - lastFpsTimestamp
        if dt >= 1.0 {
            let fps = Int(Double(frameCounter) / dt)
            let ram = SwitchNCEEngine.probeRuntimeEnvironment().residentMemoryMB
            hudLabel.text = "  \(fps) FPS • \(ram) MB • \(engine.gpuBackendSummary)  "
            frameCounter = 0
            lastFpsTimestamp = link.timestamp
        }
    }

    private func setupBluetoothControllers() {
        NotificationCenter.default.addObserver(
            forName: .GCControllerDidConnect, object: nil, queue: .main
        ) { [weak self] note in
            guard let ctrl = note.object as? GCController,
                  let pad = ctrl.extendedGamepad else { return }
            pad.valueChangedHandler = { [weak self] gp, _ in
                var mask: UInt64 = 0
                if gp.buttonA.isPressed { mask |= SwitchHidButton.a.rawValue }
                if gp.buttonB.isPressed { mask |= SwitchHidButton.b.rawValue }
                if gp.buttonX.isPressed { mask |= SwitchHidButton.x.rawValue }
                if gp.buttonY.isPressed { mask |= SwitchHidButton.y.rawValue }
                if gp.leftShoulder.isPressed { mask |= SwitchHidButton.l.rawValue }
                if gp.rightShoulder.isPressed { mask |= SwitchHidButton.r.rawValue }
                if gp.dpad.up.isPressed { mask |= SwitchHidButton.dUp.rawValue }
                if gp.dpad.down.isPressed { mask |= SwitchHidButton.dDown.rawValue }
                if gp.dpad.left.isPressed { mask |= SwitchHidButton.dLeft.rawValue }
                if gp.dpad.right.isPressed { mask |= SwitchHidButton.dRight.rawValue }
                self?.engine.updateHidButtons(mask)
            }
        }
    }

    @objc private func exitTapped() {
        dismiss(animated: true)
    }
}
