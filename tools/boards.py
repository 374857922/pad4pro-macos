# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Board registry and Project-ID-to-board binding for Erhai-family tablets.

Keeps SoC-common code and installer transactions decoupled from any single
hardware SKU while enforcing strict model, Project ID, and GPT geometry checks.
"""
from dataclasses import dataclass
import os
from pathlib import Path
import tomllib

REPO = Path(__file__).resolve().parents[1]
BOARDS_DIR = REPO / 'boards'
DEFAULT_BOARD = 'erhai'
BOARD_ENV = 'ERHAI_BOARD'


@dataclass(frozen=True)
class BoardSpec:
    board_id: str
    board_dir: Path
    board_toml: Path
    gop_toml: Path
    dts: Path
    product_name: str
    project_ids: tuple[str, ...]
    model_exact: tuple[str, ...]
    model_substrings: tuple[str, ...]
    raw: dict

    @property
    def installer(self) -> dict:
        return self.raw['installer']


def _load_spec(board_dir: Path) -> BoardSpec:
    board_toml = board_dir / 'board.toml'
    if not board_toml.is_file():
        raise ValueError(f'Board directory {board_dir} is missing board.toml')
    raw = tomllib.loads(board_toml.read_text(encoding='utf-8'))
    board_meta = raw.get('board', {})
    board_id = board_meta.get('id', board_dir.name)
    inst = raw['installer']
    raw_pids = inst.get('project_ids') or [inst['project_id']]
    project_ids = tuple(str(pid) for pid in raw_pids)
    if not project_ids:
        raise ValueError(f'Board {board_id} defines no project_ids')

    product_name = raw['adt']['product']['string']['product-name']
    # Preserve upstream erhai model matching defaults when not explicitly declared.
    default_exact = (product_name,)
    default_substrings = (',erhai-',)
    model_exact = tuple(inst.get('model_exact', default_exact))
    model_substrings = tuple(inst.get('model_substrings', default_substrings))

    gop_toml = board_dir / 'gop.toml'
    if not gop_toml.is_file():
        gop_toml = BOARDS_DIR / DEFAULT_BOARD / 'gop.toml'

    dts_name = board_meta.get('dts', f'{board_id}.dts')
    dts = board_dir / dts_name
    if not dts.is_file():
        fallback_dts = board_dir / 'erhai.dts'
        dts = fallback_dts if fallback_dts.is_file() else (BOARDS_DIR / DEFAULT_BOARD / 'erhai.dts')

    return BoardSpec(
        board_id=board_id,
        board_dir=board_dir,
        board_toml=board_toml,
        gop_toml=gop_toml,
        dts=dts,
        product_name=product_name,
        project_ids=project_ids,
        model_exact=model_exact,
        model_substrings=model_substrings,
        raw=raw,
    )


def list_boards(repo: Path | None = None) -> dict[str, BoardSpec]:
    """Discover all board profiles under boards/ and enforce unique Project ID ownership."""
    root = (repo / 'boards') if repo is not None else BOARDS_DIR
    boards: dict[str, BoardSpec] = {}
    pid_owners: dict[str, str] = {}
    for entry in sorted(root.iterdir()):
        if not entry.is_dir() or not (entry / 'board.toml').is_file():
            continue
        spec = _load_spec(entry)
        if spec.board_id in boards:
            raise ValueError(f'Duplicate board id {spec.board_id!r}')
        for pid in spec.project_ids:
            if pid in pid_owners:
                raise ValueError(
                    f'Project ID {pid!r} is claimed by both {pid_owners[pid]!r} and {spec.board_id!r}'
                )
            pid_owners[pid] = spec.board_id
        boards[spec.board_id] = spec
    return boards


def default_board_id() -> str:
    return os.environ.get(BOARD_ENV, '').strip() or DEFAULT_BOARD


def resolve_board(board_id: str | None = None, *, repo: Path | None = None) -> BoardSpec:
    """Resolve a BoardSpec by explicit id, ERHAI_BOARD env var, or DEFAULT_BOARD."""
    boards = list_boards(repo=repo)
    chosen = (board_id or default_board_id()).strip()
    if chosen not in boards:
        available = ', '.join(sorted(boards))
        raise ValueError(f'Unknown board {chosen!r}; available boards: {available}')
    return boards[chosen]


def board_for_project_id(project_id: str, *, repo: Path | None = None) -> BoardSpec | None:
    """Look up the unique BoardSpec bound to a bootloader oplusboot.prjname Project ID."""
    pid = str(project_id).strip()
    for spec in list_boards(repo=repo).values():
        if pid in spec.project_ids:
            return spec
    return None


def extract_project_id(cmdline_words: list[str] | tuple[str, ...]) -> str | None:
    """Extract the oplusboot.prjname=<id> token from kernel cmdline words."""
    prefix = 'oplusboot.prjname='
    for word in cmdline_words:
        if word.startswith(prefix):
            val = word[len(prefix):].strip()
            if val:
                return val
    return None


def model_matches(spec: BoardSpec, model: str | None) -> bool:
    """Return True iff live DT MODEL satisfies the board's exact or substring match rules."""
    if not model:
        return False
    if model in spec.model_exact:
        return True
    return any(token in model for token in spec.model_substrings)


def match_device(
    model: str | None,
    cmdline_words: list[str] | tuple[str, ...],
    *,
    expected_board_id: str | None = None,
    repo: Path | None = None,
) -> tuple[BoardSpec, str]:
    """Bind a connected device to its BoardSpec via Project ID and validate its model string.

    Raises ValueError if the Project ID is missing/unknown, does not match expected_board_id,
    or the live device-tree MODEL does not match the bound board profile.
    """
    pid = extract_project_id(cmdline_words)
    if not pid:
        raise ValueError('Wrong board project ID')
    detected = board_for_project_id(pid, repo=repo)
    if detected is None:
        raise ValueError(f'Wrong board project ID ({pid})')
    if expected_board_id is not None:
        expected = resolve_board(expected_board_id, repo=repo)
        if detected.board_id != expected.board_id:
            raise ValueError(
                f'Wrong board project ID: expected board {expected.board_id} '
                f'({"/".join(expected.project_ids)}), connected tablet reports '
                f'{pid} (board {detected.board_id})'
            )
    if not model_matches(detected, model):
        raise ValueError(f'Wrong tablet model for board {detected.board_id}: {model!r}')
    return detected, pid
