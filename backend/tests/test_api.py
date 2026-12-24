import sys
from pathlib import Path

import httpx
import pytest

from app import main
from app.settings import Settings


@pytest.mark.parametrize("debug", [True, False])
def test_cli_selects_separate_database(monkeypatch, debug: bool) -> None:
    selected = []
    monkeypatch.setattr(sys, "argv", ["app.main"] + (["--debug"] if debug else []))
    monkeypatch.setattr(main, "create_app", selected.append)
    monkeypatch.setattr(main.uvicorn, "run", lambda *args, **kwargs: None)
    main.main()
    expected = Settings.db_path.with_name("debug.db") if debug else Settings.db_path
    assert selected[0].db_path == expected


@pytest.mark.asyncio
@pytest.mark.parametrize("debug", [True, False])
async def test_injection_never_establishes_a_ble_connection(tmp_path: Path, debug: bool) -> None:
    app = main.create_app(Settings(db_path=tmp_path / "test.db", debug_mode=debug))
    try:
        async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://test") as client:
            resp = await client.post("/api/debug/inject", json={"kind": "garbage_then_valid"})
            assert resp.status_code == (200 if debug else 403)
            assert (await client.get("/api/readings")).json()["stats"]["total"] == int(debug)
            assert not (await client.get("/api/devices")).json()["items"][0]["online"]
    finally:
        app.state.db.close()
