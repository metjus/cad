import os

# widget tests run without a display (CI, headless machines)
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
