//! The MKWMP server, `server` (`server.exe` on Windows): the shared NPLN server program (`npln/rust/server`, which says
//! what its commands are) as MKWMP, with Mario Kart World's rules.

#[tokio::main]
async fn main() {
    npln_server::run(mkwmp_rules::PRODUCT, std::sync::Arc::new(mkwmp_rules::WorldRules)).await
}
