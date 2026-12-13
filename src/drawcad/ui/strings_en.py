"""All user-visible text of the app (English). No emoji anywhere in the UI."""

APP_NAME = "DrawCAD"

# environment
ENV_TITLE = "Claude Code is needed"
ENV_CHECK = "Check again"
ENV_SIGN_IN = "Sign in"
ENV_CHECKING = "Checking Claude Code..."
ENV_READY = "Claude Code {version} is ready ({method})."

# start screen
START_TITLE = "New model"
START_SUBTITLE = "Turn a technical drawing into an exact parametric 3D model."
START_MODE_DRAWING = "Technical drawing (PDF, PNG, JPG, several pages or views)"
START_MODE_PHOTO = "Photo of an object (coming in a later version)"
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
START_NO_NAME = "Enter a part name."
FILE_FILTER = "Drawings (*.pdf *.png *.jpg *.jpeg *.webp)"

# project screen
STATE_TEXT = {
    "new": "Ready to start",
    "transcribing": "Claude is transcribing the poor drawing",
    "redraw_review": "Check the redrawn drawing",
    "analyzing": "Claude is reading the drawing",
    "needs_input": "Your input is needed",
    "estimating": "Claude is estimating missing values",
    "modeling": "Claude is building the model",
    "verifying": "Verifying the model",
    "repairing": "Claude is fixing verification errors",
    "done": "Model verified",
    "editing": "Claude is changing the model",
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
MISSING_INTRO = "Claude could not find everything needed to model the part. Decide for each item:"
MISSING_ENTER = "Enter value"
MISSING_ESTIMATE = "Let Claude estimate"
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
    "Read": "Reading {file}",
    "Skill": "Loading guide: {skill}",
}
RETRY_TEXT = (
    "Claude is busy or the subscription limit was reached ({error}). "
    "Retrying in {seconds:.0f} s (attempt {attempt} of {max})."
)
TOOLS_FAILED = "The DrawCAD tools could not start inside Claude Code."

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
CHANGES_PENDING = "{n} changed value(s). Apply to rebuild and verify the model (no Claude needed)."
NOT_A_NUMBER = "{dim}: enter a number"
CHAT_TITLE = "Ask Claude for a change"
CHAT_PLACEHOLDER = (
    "Describe the change, e.g. 'add a 1 mm chamfer on all outer edges' or "
    "'the pocket is on the other side'"
)
CHAT_SEND = "Send"
FIX_WITH_CLAUDE = "Fix with Claude"
COMPARE_DRAWING = "Compare with drawing"
COMPARE_TITLE = "Model over the drawing"
COMPARE_HELP = (
    "Red: visible edges of the model. Blue dashed: hidden edges. Drawn over the drawing "
    "(faded). Lines of the drawing without a red line on them show a difference."
)
COMPARE_RUNNING = "Drawing the views..."
COMPARE_NONE = "There are no drawing views with a marked region to compare."
RUN_REVIEW = "Independent check"
FIX_FINDINGS = "Fix findings with Claude"
FIX_FINDINGS_TIP = "Send the differences found by the independent check to Claude to fix"
AUTO_REVIEW = "Independent check after every model (uses more of your Claude limit)"
LIVE_PREVIEW = "Live preview"

TOOL_ERROR_RETRY = "Claude reads this message, corrects the problem and tries again."
IMAGE_FILTER = "Images (*.png *.jpg *.jpeg *.webp)"
START_DROP_HINT = "or drop drawing files here"
CHAT_ATTACH = "Attach picture..."
CHAT_ATTACH_TIP = (
    "Add a photo, sketch or screenshot that Claude should look at. "
    "You can also drop images here or paste one with Ctrl+V."
)
CHAT_ATTACH_REMOVE = "Remove this picture"

QUALITY_TITLE = "Low quality drawing"
QUALITY_TEXT = (
    "The drawing looks too poor to read every dimension reliably:\n\n{problems}\n\n"
    "Small digits may be misread, and a misread dimension gives a wrong model. "
    "The best fix is a better file (a PDF from CAD, or a scan at 300 dpi).\n\n"
    "Redraw first: the app sharpens the image and Claude transcribes every text it can read "
    "with certainty. You confirm or correct each unclear item before modelling starts. "
    "Nothing is guessed."
)
QUALITY_REDRAW = "Redraw first (recommended)"
QUALITY_CONTINUE = "Continue anyway"
REDRAW_TITLE = "Check the redrawn drawing"
REDRAW_INTRO = (
    "Left: the sharpened original. Right: the clean copy. Blue text is what Claude read with "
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
    "Claude transcribed the text of the drawing. Check the unclear readings before the "
    "analysis starts."
)
