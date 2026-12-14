# preview.py

A Python standard-library fixture server. It binds to 127.0.0.1, injects the simulation label and serves the production assets against fixture responses. The dashboard cannot switch the preview to a live controller. The demo history is synthetic and loaded only by this server.

Run `python -B preview/preview.py` from the app folder. Optionally pass `--port` or `--scenario`. Scenarios are `demo`, `live`, `empty`, `stale`, `disconnected`, `failed-command` and `discovered`. To exercise recovery in the same browser session, change the active fixture with a localhost request:

```powershell
Invoke-RestMethod -Method Post -Uri 'http://127.0.0.1:7080/__preview/scenario' -ContentType 'application/json' -Body '{"name":"disconnected"}'
Invoke-RestMethod -Method Post -Uri 'http://127.0.0.1:7080/__preview/scenario' -ContentType 'application/json' -Body '{"name":"live"}'
```
