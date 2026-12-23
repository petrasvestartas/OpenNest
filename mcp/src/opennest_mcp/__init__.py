"""MCP server for OpenNest: 2D nesting of parts on sheets for Claude and other MCP clients."""

from importlib.metadata import PackageNotFoundError
from importlib.metadata import version

try:
    __version__ = version("opennest-mcp")
except PackageNotFoundError:
    __version__ = "0.0.0"
