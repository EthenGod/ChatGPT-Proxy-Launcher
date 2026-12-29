#[test]
fn release_page_and_referenced_assets_are_embedded() {
    let context: tauri::Context<tauri::Wry> = tauri::generate_context!();
    assert!(!matches!(
        context.config().build.frontend_dist,
        Some(tauri::utils::config::FrontendDist::Url(_))
    ));
    assert_eq!(
        context.assets().get(&"prototype.html".into()).is_some(),
        cfg!(feature = "ui-prototype"),
        "Only the prototype build may embed the simulated entry"
    );
    for entry in ["index.html", "prototype.html"] {
        if entry == "prototype.html" && !cfg!(feature = "ui-prototype") {
            continue;
        }
        let page = context
            .assets()
            .get(&entry.into())
            .unwrap_or_else(|| panic!("missing embedded page: {entry}"));
        let html = std::str::from_utf8(&page).unwrap();
        assert!(html.contains("id=\"root\""));
        for marker in ["src=\"/", "href=\"/"] {
            for reference in html.split(marker).skip(1) {
                let path = reference.split('"').next().unwrap();
                assert!(
                    context.assets().get(&path.into()).is_some(),
                    "missing embedded asset: {path}"
                );
            }
        }
    }
}

#[test]
fn window_navigation_matches_the_build_boundary() {
    let packaged = !cfg!(debug_assertions);
    for (url, allowed) in [
        ("http://tauri.localhost/", packaged),
        ("http://tauri.localhost/index.html#settings", packaged),
        (
            "http://tauri.localhost/prototype.html",
            packaged && cfg!(feature = "ui-prototype"),
        ),
        ("http://tauri.localhost:5174/", false),
        ("http://tauri.localhost.example.com/", false),
        ("http://tauri.localhost@127.0.0.1/", false),
        ("http://user@tauri.localhost/", false),
        ("http://127.0.0.1:5174/", !packaged),
        ("http://127.0.0.1:5175/", false),
        ("http://user@127.0.0.1:5174/", false),
        ("https://example.com/", false),
        ("data:text/html,test", false),
        ("file:///C:/test.html", false),
    ] {
        assert_eq!(
            crate::bootstrap::allows_navigation(&url.parse().unwrap()),
            allowed,
            "{url}"
        );
    }
}
