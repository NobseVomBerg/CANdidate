"""CANopen Bench plugin for CANdidate, the ESP32 CANopen reference node.

``image`` and ``download`` need neither the bench nor python-canopen: they are the update
sequence that ``tools/update.py`` shares with the plugin. Everything that talks to the bench
lives in the other modules and is imported only through the plugin's entry point.
"""
