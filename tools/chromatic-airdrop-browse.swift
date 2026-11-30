import Foundation
import Network

let parameters = NWParameters()
parameters.includePeerToPeer = true
let browser = NWBrowser(for: .bonjour(type: "_airdrop._tcp", domain: "local."), using: parameters)
let queue = DispatchQueue(label: "chromatic-airdrop-browser")

browser.stateUpdateHandler = { state in
    if case .ready = state {
        let message = "Peer-to-peer discovery is active. Share the ROM with Chromatic from Finder.\n"
        FileHandle.standardOutput.write(Data(message.utf8))
    } else if case .failed(let error) = state {
        let message = "Could not start peer-to-peer discovery: \(error)\n"
        FileHandle.standardError.write(Data(message.utf8))
        exit(1)
    }
}

browser.start(queue: queue)
queue.asyncAfter(deadline: .now() + .seconds(600)) {
    browser.cancel()
    exit(0)
}
dispatchMain()
