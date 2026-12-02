import UIKit

@_silgen_name("share_abi_probe") func teyraTestShare() -> Int32

@main
final class TestApplication: UIResponder, UIApplicationDelegate {
    func application(_ application: UIApplication,
                     configurationForConnecting session: UISceneSession,
                     options: UIScene.ConnectionOptions) -> UISceneConfiguration {
        let configuration = UISceneConfiguration(name: "Default", sessionRole: session.role)
        configuration.delegateClass = TestScene.self
        return configuration
    }
}

@objc(TestScene)
final class TestScene: UIResponder, UIWindowSceneDelegate {
    var window: UIWindow?

    func scene(_ scene: UIScene, willConnectTo session: UISceneSession,
               options: UIScene.ConnectionOptions) {
        guard let windowScene = scene as? UIWindowScene else { return }
        let window = UIWindow(windowScene: windowScene)
        let root = UIViewController()
        root.view.backgroundColor = .systemBackground
        window.rootViewController = root
        window.makeKeyAndVisible()
        self.window = window
        DispatchQueue.main.asyncAfter(deadline: .now() + 2) {
            let status = teyraTestShare()
            guard status == 0 else { NSLog("SHARE_HOST_ERROR %d", status); return }
            DispatchQueue.main.asyncAfter(deadline: .now() + 3) {
                if root.presentedViewController is UIActivityViewController {
                    NSLog("SHARE_VISIBLE")
                } else {
                    NSLog("SHARE_NOT_VISIBLE")
                }
            }
        }
    }
}
