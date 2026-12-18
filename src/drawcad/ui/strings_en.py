"""All user-visible text of the app (English). No emoji anywhere in the UI."""

APP_NAME = "DrawCAD"

# environment
ENV_TITLE = "Connect your AI"
ENV_SUBTITLE = (
    "DrawCAD works with the AI subscription you already have. Nothing is sent through an API "
    "and no API key is used."
)
ENV_CHECK = "Check again"
ENV_SIGN_IN = "Sign in"
ENV_CHECKING = "Checking {ai}..."
ENV_READY = "{ai} is ready ({version}, {method})."
ENV_USE_OTHER = "Use {ai} instead"
ENV_SETTINGS = "Settings..."

# start screen
START_TITLE = "New model"
START_SUBTITLE = "Turn a technical drawing into an exact parametric 3D model."
START_MODE_DRAWING = "Technical drawing (PDF, PNG, JPG, several pages or views)"
START_MODE_PHOTO = "Photo of an object (approximate model)"
START_MODE_DRAWING_SHORT = "Drawing"
START_MODE_PHOTO_SHORT = "Photo"
START_KNOWN = "Known dimension"
START_KNOWN_HINT = "One real size you know, e.g. 'overall height 85 mm' (leave empty to estimate)"
START_HERO_1 = "From drawing"
START_HERO_2 = "to verified 3D."
START_HERO_SUB = (
    "Drop a technical drawing. The AI reads every dimension, builds a parametric model, and "
    "DrawCAD measures the solid against the drawing to 0.01 mm before you export it."
)
START_DROP_TITLE = "Drop drawings here"
START_DROP_SUB = "PDF, PNG, JPG or WEBP, several pages or views"
START_PHOTO_DROP_TITLE = "Drop photos here"
START_PHOTO_DROP_SUB = "JPG, PNG or WEBP, ideally straight views with a ruler in the picture"
START_STEPS = ["Read", "Ask", "Model", "Verify", "Export"]
START_NO_RECENT = "Your projects appear here."
START_FILES = "Drawing files"
START_ADD_FILES = "Add files..."
START_CLEAR_FILES = "Clear"
START_NAME = "Part name"
START_NOTE = "Note (optional)"
START_NOTE_HINT = "Purpose, material, process, e.g. 'machined, AlMgSi1' or 'FDM print'"
START_BEGIN = "Start analysis"
START_RECENT = "Recent projects"
START_OPEN = "Open"
START_OPEN_FOLDER = "Open project folder..."
START_NO_FILES = "Add at least one drawing file."
START_PHOTO_FILTER = "Photos (*.png *.jpg *.jpeg *.webp)"
START_NO_NAME = "Enter a part name."
FILE_FILTER = "Drawings (*.pdf *.png *.jpg *.jpeg *.webp)"

# project screen
STATE_TEXT = {
    "new": "Ready to start",
    "transcribing": "Transcribing the poor drawing",
    "redraw_review": "Check the redrawn drawing",
    "analyzing": "Reading the drawing",
    "needs_input": "Your input is needed",
    "estimating": "Estimating missing values",
    "modeling": "Building the model",
    "verifying": "Verifying the model",
    "repairing": "Fixing verification errors",
    "done": "Model verified",
    "editing": "Changing the model",
    "reviewing": "Independent check against the drawing",
    "stopped": "Stopped",
    "failed": "Something went wrong",
}
LOG_TITLE = "Steps"
CANCEL = "Cancel"
RETRY_MODEL = "Model again"
RETRY_ANALYSIS = "Analyse again"
BACK_HOME = "All projects"
OPEN_FOLDER = "Open folder"

# missing data
MISSING_TITLE = "Missing or unclear information"
MISSING_INTRO = "The AI could not find everything needed to model the part. Decide for each item:"
MISSING_ENTER = "Enter value"
MISSING_ESTIMATE = "Let the AI estimate"
MISSING_ACCEPT = "Accept estimate"
MISSING_STOP = "Stop modelling"
MISSING_ESTIMATE_RUN = "Estimate selected"
MISSING_CONTINUE = "Continue"
MISSING_ESTIMATE_TEXT = "Estimate: {value:g} mm, confidence {confidence:.0%}. {reasoning}"
MISSING_NEED_ANSWER = "Choose an option for every item."
MISSING_NEED_ESTIMATES = "Run the estimate first, or choose another option."
WARNINGS_TITLE = "Warnings"

# result
TABLE_TITLE = "Dimensions"
TABLE_HEADERS = ["ID", "Name", "Drawing", "Tolerance", "Model", "Deviation", "Source", "Status"]
STATUS_TEXT = {
    "ok": "OK",
    "fail": "Out of limit",
    "unverifiable": "Not checked automatically",
    "no_check": "No check",
    "error": "Error",
    "unknown_dimension": "Unknown",
    None: "",
}
SOURCE_TEXT = {
    "drawing": "Drawing",
    "derived": "Derived",
    "standard": "Standard",
    "user": "You",
    "estimated": "Estimated",
    "missing": "Missing",
}
LEGEND = (
    "Orange: estimated values. Red: out of limit. Double-click a value in the Drawing "
    "column to change it (bold rows drive the model)."
)
EXPORT_TITLE = "Export"
EXPORT_STEP = "Export STEP"
EXPORT_STL = "Export STL"
EXPORT_BUTTON = "Export..."
EXPORT_FORMAT = "Format"
EXPORT_FORMATS = {
    "step": "STEP (CAD, exact)",
    "stl": "STL (3D printing)",
    "3mf": "3MF (3D printing, slicers)",
    "obj": "OBJ (mesh)",
    "glb": "GLB (web, AR, viewers)",
}
EXPORT_NOT_VERIFIED = (
    "The current version has not passed verification, so it is not exported. "
    "Use 'Fix with AI' or restore a verified version from the history."
)
EXPORT_CHECKED = "Checked after writing: {detail}"
PRINT_CHECK = "3D print check"
PRINT_TITLE = "3D print check"
PRINT_RUNNING = "Checking the part for 3D printing..."
PRINT_PRINTER = "Printer build volume (mm)"
PRINT_MIN_WALL = "Minimum wall (mm)"
HISTORY = "History"
HISTORY_TITLE = "Version history"
HISTORY_HEADERS = ["Version", "Change", "By", "Time", "Result"]
HISTORY_RESTORE = "Restore this version"
HISTORY_RESTORE_TIP = "Copies the version back as a new version and verifies it; nothing is lost"
HISTORY_AUTHORS = {"claude": "AI", "user": "You", "app": "App"}
HISTORY_RESULT = {True: "Passed", False: "Failed", None: ""}
SETTINGS = "Settings"
SETTINGS_TITLE = "Settings"
SETTINGS_AI = "AI assistant"
SETTINGS_AI_HELP = (
    "Both use your own subscription through its official command line tool, never an API key."
)
SETTINGS_CLAUDE = "Claude"
SETTINGS_CLAUDE_SUB = "Claude Code, signed in with Claude Pro, Max, Team or Enterprise"
SETTINGS_CHATGPT = "ChatGPT"
SETTINGS_CHATGPT_SUB = "Codex CLI, signed in with ChatGPT Plus, Pro, Business, Edu or Enterprise"
SETTINGS_MODEL = "Model"
SETTINGS_EFFORT = "Reasoning effort"
SETTINGS_PATH = "Program (optional)"
SETTINGS_PATH_HINT = "Found automatically; set only if it is installed elsewhere"
SETTINGS_GENERAL = "General"
SETTINGS_PROJECTS = "Projects folder"
SETTINGS_TIMEOUT = "Build time limit (s)"
SETTINGS_PRINTER = "3D printer build volume (mm)"
SETTINGS_BROWSE = "Browse..."
SETTINGS_SAVE = "Save"
SETTINGS_STATUS_UNKNOWN = "Not checked yet"
SETTINGS_STATUS_CHECKING = "Checking..."
SETTINGS_STATUS_OK = "Signed in ({method}), version {version}"
SETTINGS_STATUS_MISSING = "Not installed. See the setup screen for how to install it."
SETTINGS_SIGN_IN_TIP = "Opens the sign-in of this AI; finish it in the browser window that opens"
SETTINGS_SIGN_IN_STARTED = "Sign-in opened. Finish it in the browser, then click Test connection."
SETTINGS_TEST = "Test connection"
SETTINGS_TEST_TIP = "Checks that the program is installed and signed in with your subscription"
SETTINGS_MODELLING = "Modelling"
SETTINGS_UNITS = "Units shown"
SETTINGS_DECIMALS = "Decimal places"
SETTINGS_TOLERANCE = "Default general tolerance"
SETTINGS_TOLERANCE_NONE = "None (only what the drawing says)"
SETTINGS_TOLERANCE_TIP = "Used when the drawing does not name a general tolerance standard"
SETTINGS_EXPORT_FORMAT = "Default export format"
SETTINGS_EXPORT_QUALITY = "Default mesh quality (STL, 3MF, OBJ, GLB)"
SETTINGS_EXPORT_QUALITY_TIP = "Finer meshes follow curves more closely but make bigger files"
SETTINGS_UNITS_NOTE = (
    "Models are always built and exported in millimetres; units only change what you see."
)
SETTINGS_UPDATES = "Updates"
SETTINGS_UPDATES_LABEL = "Check for updates when DrawCAD starts"
SETTINGS_THEME = "Appearance"
SETTINGS_FONT = "Text size"
AI_BADGE = "{ai}  {model}"
AI_BADGE_TIP = "AI assistant and model. Click to change."
EXPORT_QUALITY = "Mesh quality"
EXPORT_QUALITIES = {"coarse": "Coarse", "standard": "Standard", "fine": "Fine"}
EXPORT_DONE = "Saved {path}"
EXPORT_FAILED = "Export failed: {error}"
SAVE_AS = "Save as"

# viewer
VIEWER_EMPTY = "The 3D model appears here when it has been built."
VIEW_FIT = "Fit"
VIEW_FIT_TIP = "Fit the model into the view"
VIEW_FRONT = "Front"
VIEW_TOP = "Top"
VIEW_RIGHT = "Right"
VIEW_ISO = "Iso"
SECTION = "Section"
SECTION_TIP = "Cut the model with a plane normal to {axis}"
MEASURE = "Measure"
MEASURE_TIP = "Click two points to measure; snaps to corners, edge midpoints and circle centres"
MEASURE_HINT = "Click the first point."
MEASURE_SECOND = "First point ({kind}). Click the second point."
MEASURE_RESULT = "Distance {d:.3f} mm   dX {dx:.3f}   dY {dy:.3f}   dZ {dz:.3f}"

# agent log
TOOL_TEXT = {
    "get_context": "Reading the project",
    "write_analysis": "Saving the analysis",
    "write_model": "Writing the model: {step}",
    "edit_model": "Changing the model: {step}",
    "build": "Building the model",
    "verify": "Verifying all dimensions",
    "measure": "Measuring the model",
    "lookup_standard": "Looking up a standard value ({table})",
    "draw_views": "Comparing the model with the drawing views",
    "render_views": "Looking at the model",
    "report_review": "Writing the check result",
    "zoom_drawing": "Zooming into the drawing",
    "check_printability": "Checking the part for 3D printing",
    "shell": "Looking at the project files",
    "Read": "Reading {file}",
    "Skill": "Loading guide: {skill}",
}
RETRY_TEXT = (
    "The AI is busy or the subscription limit was reached ({error}). "
    "Retrying in {seconds:.0f} s (attempt {attempt} of {max})."
)
RETRY_SIMPLE = "The AI service reports: {error}"
TOOLS_FAILED = "The DrawCAD tools could not start inside the AI assistant."

# --- updates ---
UPDATE_AVAILABLE = "DrawCAD {version} is available (you have {current})."
UPDATE_NOW = "Update now"
UPDATE_LATER = "Later"
UPDATE_SKIP = "Skip this version"
UPDATE_NOTES = "What's new"
UPDATE_DOWNLOADING = "Downloading DrawCAD {version}... {percent}%"
UPDATE_INSTALLING = (
    "Installing DrawCAD {version}. DrawCAD closes now, the installer shows its progress "
    "and starts DrawCAD again."
)
UPDATE_RESTARTING = "DrawCAD {version} is installed. Restarting..."
UPDATE_BUSY = "Finish or stop the current run first, then update."
UPDATE_FAILED = "Update failed: {error}"
UPDATE_NONE = "DrawCAD {current} is up to date."
UPDATE_CHECK = "Check for updates"
UPDATE_CHECKING = "Checking for updates..."
VERSION_LABEL = "DrawCAD {version}"

# --- phase 2: changes, comparison, review ---
APPLY_CHANGES = "Apply changes"
DISCARD_CHANGES = "Discard"
CHANGES_PENDING = "{n} changed value(s). Apply to rebuild and verify the model (no AI needed)."
NOT_A_NUMBER = "{dim}: enter a number"
CHAT_TITLE = "Ask the AI for a change"
CHAT_PLACEHOLDER = (
    "Describe the change, e.g. 'add a 1 mm chamfer on all outer edges' or "
    "'the pocket is on the other side'"
)
CHAT_SEND = "Send"
FIX_WITH_AI = "Fix with AI"
COMPARE_DRAWING = "Compare with drawing"
COMPARE_TITLE = "Model over the drawing"
COMPARE_HELP = (
    "Red: visible edges of the model. Blue dashed: hidden edges. Drawn over the drawing "
    "(faded). Lines of the drawing without a red line on them show a difference."
)
COMPARE_RUNNING = "Drawing the views..."
COMPARE_NONE = "There are no drawing views with a marked region to compare."
RUN_REVIEW = "Independent check"
FIX_FINDINGS = "Fix findings with AI"
FIX_FINDINGS_TIP = "Send the differences found by the independent check to the AI to fix"
AUTO_REVIEW = "Independent check after every model (uses more of your subscription limit)"
LIVE_PREVIEW = "Live preview"

TOOL_ERROR_RETRY = "The AI reads this message, corrects the problem and tries again."
IMAGE_FILTER = "Images (*.png *.jpg *.jpeg *.webp)"
START_DROP_HINT = "or drop drawing files here"
CHAT_ATTACH = "Attach picture..."
CHAT_ATTACH_TIP = (
    "Add a photo, sketch or screenshot that the AI should look at. "
    "You can also drop images here or paste one with Ctrl+V."
)
CHAT_ATTACH_VIEW = "Attach 3D view"
CHAT_ATTACH_VIEW_TIP = (
    "Adds a picture of the 3D view exactly as you see it now. Turn, cut or measure the model "
    "first so the wrong place is visible."
)
CHAT_ATTACH_VIEW_FAILED = "The 3D view could not be captured"
CHAT_MISTAKE = "This is a mistake in the model: check it against the drawing"
CHAT_MISTAKE_TIP = (
    "The AI treats your text as a hint where the model may be wrong, checks that place on "
    "the drawing, fixes it if the drawing confirms it, and tells you if it is not a mistake."
)
CHAT_MISTAKE_PLACEHOLDER = (
    "Where do you think the model is wrong? e.g. 'the left hole should be 8 mm from the edge, "
    "see the front view' or 'this pocket goes through on the drawing'"
)
EXPORT_LOG = "Export log"
EXPORT_LOG_TIP = (
    "Saves one zip file with the step log, the AI logs, the model and the settings, "
    "to send when something goes wrong"
)
EXPORT_LOG_TITLE = "Save problem report"
EXPORT_LOG_FILTER = "Zip file (*.zip)"
EXPORT_LOG_DONE = "Problem report saved: {path}"
EXPORT_LOG_FAILED = "The problem report could not be saved: {error}"
CHAT_ATTACH_REMOVE = "Remove this picture"

QUALITY_TITLE = "Low quality drawing"
QUALITY_TEXT = (
    "The drawing looks too poor to read every dimension reliably:\n\n{problems}\n\n"
    "Small digits may be misread, and a misread dimension gives a wrong model. "
    "The best fix is a better file (a PDF from CAD, or a scan at 300 dpi).\n\n"
    "Redraw first: the app sharpens the image and the AI transcribes every text it can read "
    "with certainty. You confirm or correct each unclear item before modelling starts. "
    "Nothing is guessed."
)
QUALITY_REDRAW = "Redraw first (recommended)"
QUALITY_CONTINUE = "Continue anyway"
REDRAW_TITLE = "Check the redrawn drawing"
REDRAW_INTRO = (
    "Left: the sharpened original. Right: the clean copy. Blue text is what the AI read with "
    "certainty; red frames are readings it is not sure of. For each red item compare with the "
    "original, correct the reading if needed and tick 'Confirmed', or tick 'Unreadable' if it "
    "cannot be read. Unreadable values become missing dimensions that you decide later. "
    "Mouse wheel zooms; click a row to jump to it."
)
REDRAW_PAGE = "Page"
REDRAW_ORIGINAL = "Original (sharpened)"
REDRAW_CLEAN = "Redrawn"
REDRAW_COLUMNS = ["Item", "Type", "Reading", "Confirmed", "Unreadable", "What is unclear"]
REDRAW_ONLY_OPEN = "Show only unclear items"
REDRAW_UPDATE = "Update preview"
REDRAW_SAVE = "Save redrawn drawing..."
REDRAW_SAVE_FILTER = "PDF (*.pdf);;PNG image, first page (*.png)"
REDRAW_SAVED = "Saved: {path}"
REDRAW_CONTINUE = "Use it and start the analysis"
REDRAW_OK_TIP = "The reading in the 'Reading' column matches the original"
REDRAW_UNREADABLE_TIP = "Cannot be read: the value becomes a missing dimension"
REDRAW_CERTAIN = "read with certainty"
REDRAW_OPEN = "{n} item(s) still need your check"
REDRAW_ALL_DONE = "All items are checked"
REDRAW_NOT_DONE = "Confirm or mark as unreadable first: {ids}"
REDRAW_REVIEW_BUTTON = "Check the redrawn drawing..."
REDRAW_REVIEW_TEXT = (
    "The AI transcribed the text of the drawing. Check the unclear readings before the "
    "analysis starts."
)
