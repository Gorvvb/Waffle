# WaffleEditor workspace

The editor opens with the hierarchy on the left, the scene viewport in the center,
the inspector on the right, and Assets / Console tabs below the viewport. Drag
panel tabs to customize the layout. **Window > Reset Workspace Layout** restores
this arrangement. Panel visibility and docking are remembered between sessions.

The toolbar keeps Play, Pause / Resume, and Step above the scene. Step is enabled
only while playback is paused. The viewport has separate Select, Move, Rotate,
Scale, and Frame controls, so using a tool does not select a scene entity.

Press **Ctrl+Shift+P** or click **Commands** to search editor actions. Use the arrow
keys and Enter, or click a result. Escape closes the palette. Unavailable actions
are disabled.

| Shortcut | Action |
| --- | --- |
| Ctrl+S | Save the scene or the prefab currently being edited |
| Ctrl+Shift+S | Save the scene as a new file |
| Ctrl+N / Ctrl+O | New / open scene |
| Ctrl+Z | Undo a recorded entity edit |
| Ctrl+Shift+Z / Ctrl+Y | Redo |
| Ctrl+D | Duplicate the selected entity |
| F5 | Play / stop |
| F6 | Pause / resume playback |
| F7 | Step one frame while paused |
| Q / W / E / R | Select / move / rotate / scale, with the viewport focused |
| F | Frame the selected entity, with the viewport focused |
| F2 | Rename the selected entity, with the hierarchy focused |
| Ctrl+F | Focus asset search, with the Content Browser focused |
| Alt+Left / Alt+Right / Alt+Up | Previous / next / parent asset folder |
| Ctrl+R | Refresh assets, with the Content Browser focused |

Editor shortcuts yield to text fields. Undo history survives a play/stop cycle;
loading a different scene or entering/leaving prefab editing resets history.

The Content Browser provides clickable breadcrumbs, folder history, name search,
asset type filters, and adjustable thumbnails. Folders appear first in alphabetical
order. Search applies to the current folder; folders remain available while
filtering by asset type. Use **+ New** to create assets, and right-click an asset
for its existing rename, delete, and open actions.

The hierarchy search includes the parents of matching entities. The inspector
shows the selected entity's scene and parent, with searchable component creation.

The Console searches messages, severity, and timestamps. Severity chips show
counts and toggle visibility. **Copy visible** exports the filtered messages;
double-click a message to copy its full text. Auto-scroll follows new messages at
the bottom and pauses when you scroll up. **Resume** returns to the latest logs.
The most recent 1,000 messages are retained.
