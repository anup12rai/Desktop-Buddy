"""Local entry point: python main.py  (Render uses the uvicorn command in render.yaml)."""
import os

import uvicorn

from app import app

if __name__ == "__main__":
    uvicorn.run(app, host="0.0.0.0", port=int(os.getenv("PORT", "8000")),
                proxy_headers=True, forwarded_allow_ips="*")
