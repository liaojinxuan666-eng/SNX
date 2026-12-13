import UIKit

/// Standard Switch HID button bits (HidNpadButton) forwarded to Rust `hid` HLE service.
struct SwitchHidButton: OptionSet {
    let rawValue: UInt64
    static let a      = SwitchHidButton(rawValue: 1 << 0)
    static let b      = SwitchHidButton(rawValue: 1 << 1)
    static let x      = SwitchHidButton(rawValue: 1 << 2)
    static let y      = SwitchHidButton(rawValue: 1 << 3)
    static let l      = SwitchHidButton(rawValue: 1 << 6)
    static let r      = SwitchHidButton(rawValue: 1 << 7)
    static let zl     = SwitchHidButton(rawValue: 1 << 8)
    static let zr     = SwitchHidButton(rawValue: 1 << 9)
    static let plus   = SwitchHidButton(rawValue: 1 << 10)
    static let minus  = SwitchHidButton(rawValue: 1 << 11)
    static let dLeft  = SwitchHidButton(rawValue: 1 << 12)
    static let dUp    = SwitchHidButton(rawValue: 1 << 13)
    static let dRight = SwitchHidButton(rawValue: 1 << 14)
    static let dDown  = SwitchHidButton(rawValue: 1 << 15)
}

final class VirtualControllerView: UIView {
    var onButtonsChanged: ((UInt64) -> Void)?
    private var pressedMask: UInt64 = 0

    override init(frame: CGRect) {
        super.init(frame: frame)
        isUserInteractionEnabled = true
        setupControls()
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    private func makeButton(title: String, bit: SwitchHidButton) -> UIButton {
        let btn = UIButton(type: .system)
        btn.setTitle(title, for: .normal)
        btn.setTitleColor(.white, for: .normal)
        btn.titleLabel?.font = .boldSystemFont(ofSize: 15)
        btn.backgroundColor = UIColor(white: 1.0, alpha: 0.16)
        btn.layer.cornerRadius = 24
        btn.layer.borderColor = UIColor(white: 1.0, alpha: 0.35).cgColor
        btn.layer.borderWidth = 1
        btn.translatesAutoresizingMaskIntoConstraints = false
        btn.tag = Int(bit.rawValue)
        btn.addTarget(self, action: #selector(btnDown(_:)), for: [.touchDown, .touchDragEnter])
        btn.addTarget(self, action: #selector(btnUp(_:)), for: [.touchUpInside, .touchUpOutside, .touchCancel, .touchDragExit])
        NSLayoutConstraint.activate([
            btn.widthAnchor.constraint(equalToConstant: 48),
            btn.heightAnchor.constraint(equalToConstant: 48),
        ])
        return btn
    }

    private func setupControls() {
        let dUp    = makeButton(title: "↑", bit: .dUp)
        let dDown  = makeButton(title: "↓", bit: .dDown)
        let dLeft  = makeButton(title: "←", bit: .dLeft)
        let dRight = makeButton(title: "→", bit: .dRight)

        let btnA = makeButton(title: "A", bit: .a)
        let btnB = makeButton(title: "B", bit: .b)
        let btnX = makeButton(title: "X", bit: .x)
        let btnY = makeButton(title: "Y", bit: .y)

        let btnL = makeButton(title: "L", bit: .l)
        let btnR = makeButton(title: "R", bit: .r)

        [dUp, dDown, dLeft, dRight, btnA, btnB, btnX, btnY, btnL, btnR].forEach(addSubview)

        let safe = safeAreaLayoutGuide
        NSLayoutConstraint.activate([
            btnL.topAnchor.constraint(equalTo: safe.topAnchor, constant: 56),
            btnL.leadingAnchor.constraint(equalTo: safe.leadingAnchor, constant: 20),

            btnR.topAnchor.constraint(equalTo: safe.topAnchor, constant: 56),
            btnR.trailingAnchor.constraint(equalTo: safe.trailingAnchor, constant: -20),

            dDown.bottomAnchor.constraint(equalTo: safe.bottomAnchor, constant: -22),
            dDown.leadingAnchor.constraint(equalTo: safe.leadingAnchor, constant: 72),
            dUp.bottomAnchor.constraint(equalTo: dDown.topAnchor, constant: -36),
            dUp.centerXAnchor.constraint(equalTo: dDown.centerXAnchor),
            dLeft.centerYAnchor.constraint(equalTo: dDown.topAnchor, constant: -18),
            dLeft.trailingAnchor.constraint(equalTo: dDown.leadingAnchor, constant: -6),
            dRight.centerYAnchor.constraint(equalTo: dLeft.centerYAnchor),
            dRight.leadingAnchor.constraint(equalTo: dDown.trailingAnchor, constant: 6),

            btnB.bottomAnchor.constraint(equalTo: safe.bottomAnchor, constant: -22),
            btnB.trailingAnchor.constraint(equalTo: safe.trailingAnchor, constant: -72),
            btnX.bottomAnchor.constraint(equalTo: btnB.topAnchor, constant: -36),
            btnX.centerXAnchor.constraint(equalTo: btnB.centerXAnchor),
            btnY.centerYAnchor.constraint(equalTo: btnB.topAnchor, constant: -18),
            btnY.trailingAnchor.constraint(equalTo: btnB.leadingAnchor, constant: -6),
            btnA.centerYAnchor.constraint(equalTo: btnY.centerYAnchor),
            btnA.leadingAnchor.constraint(equalTo: btnB.trailingAnchor, constant: 6),
        ])
    }

    @objc private func btnDown(_ sender: UIButton) {
        pressedMask |= UInt64(sender.tag)
        sender.backgroundColor = UIColor(red: 0.90, green: 0.22, blue: 0.27, alpha: 0.6)
        onButtonsChanged?(pressedMask)
    }

    @objc private func btnUp(_ sender: UIButton) {
        pressedMask &= ~UInt64(sender.tag)
        sender.backgroundColor = UIColor(white: 1.0, alpha: 0.16)
        onButtonsChanged?(pressedMask)
    }
}
