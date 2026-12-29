"""Build Command and Configuration Reference.

Renders the reference documents from the same declarations the binary is generated from, so what is documented is what the code does
rather than a second description of it that has to be kept in step.

The configuration reference documents every option that can be set in the configuration file, grouped by the section it belongs to.
The command reference documents every command and, under each, the options that command takes, grouped by what they are about.

An option is described once and listed wherever it is taken, since describing it again under every command that takes it makes the
command reference too long to read. An option that is about the command itself is described with the command, one that can only be
given on the command line is described at the top of the command reference, and the rest are described in the configuration
reference."""

####################################################################################################################################
import textwrap

from common.xml import (
    xml_document_new,
    xml_node_add,
    xml_node_attribute_set,
    xml_node_child_add,
    xml_node_content_add,
    xml_node_text_add,
)
from config.parse import DEFAULT_TYPE_DYNAMIC, OPT_TYPE_BOOLEAN, SECTION_COMMAND_LINE
from help.render import bld_hlp_render_depend

# Role a user gives an option, as opposed to a role a command starts for itself
_CMD_ROLE_MAIN = "main"

# Section an option is documented under when it has none of its own
_SECTION_DEFAULT = "general"

# Sections that mean the same thing in the command reference as in the configuration reference. Anything else is about the command
# itself and is grouped under one heading there.
_SECTION_COMMAND_LIST = ("general", "log", "maintainer", "repository", "stanza")

_SECTION_COMMAND = "command"

# Width a line in a code block is wrapped at
_CODE_BLOCK_WIDTH = 80


####################################################################################################################################
def _find(item_list, name):
    """Find an entry in a list by name, or None when it is not there."""

    for item in item_list or []:
        if item.name == name:
            return item

    return None


####################################################################################################################################
def _section_title(section):
    """The heading a group of options is listed under."""

    return "%s Options" % (section[:1].upper() + section[1:])


####################################################################################################################################
def _command_main(cmd_cfg, opt_cmd_cfg):
    """Is the option given to the command by a user, i.e. neither is internal and the command takes it for the main role?"""

    return not cmd_cfg.internal and not opt_cmd_cfg.internal and _CMD_ROLE_MAIN in opt_cmd_cfg.role_list


####################################################################################################################################
def _command_block(block_list, opt_cmd_list):
    """List the commands an option is valid for."""

    if len(opt_cmd_list) > 0:
        block_list.extend(
            textwrap.wrap(
                "commands: %s" % ", ".join(opt_cmd_cfg.name for opt_cmd_cfg in opt_cmd_list),
                width=_CODE_BLOCK_WIDTH,
                subsequent_indent="    ",
                break_on_hyphens=False,
            )
        )


####################################################################################################################################
def _depend_block(block_list, opt_cmd_list, opt_cfg):
    """Describe what an option is valid with, which may differ by command."""

    # The commands are grouped by what the option is valid with for each, i.e. what the command declares or else what the option
    # declares
    depend_map = {}

    for opt_cmd_cfg in opt_cmd_list:
        depend_map.setdefault(bld_hlp_render_depend(opt_cmd_cfg.depend or opt_cfg.depend), []).append(opt_cmd_cfg.name)

    # Commands are listed when there is more than one group
    for depend, cmd_name_list in depend_map.items():
        if depend is not None:
            cmd_name = "" if len(depend_map) == 1 else " (%s)" % ", ".join(cmd_name_list)
            block_list.append("valid with%s: %s" % (cmd_name, depend))


####################################################################################################################################
def _default_value(opt_cfg, default):
    """The default of an option as it is written, i.e. the value or a tuple of map and value pairs, or None when there is none."""

    if default is None:
        return None

    if default.value is None:
        return tuple((map.map, map.value) for map in default.map_list)

    # A boolean is written the way it is given on the command line rather than the way it is declared
    if opt_cfg.type == OPT_TYPE_BOOLEAN:
        return "y" if default.value == "true" else "n"

    return default.value


####################################################################################################################################
def _default_block(block_list, opt_cmd_list, opt_cfg):
    """Describe the default of an option, which may differ by command and may be a value per value of the option it depends on."""

    # A dynamic default is worked out when the command runs, so what it depends on is described rather than a value
    if opt_cfg.default_type == DEFAULT_TYPE_DYNAMIC:
        block_list.append("default: [path of executed pgbackrest binary]")
        return

    # The commands are grouped by the default for each, i.e. what the command declares or else what the option declares
    default_option = _default_value(opt_cfg, opt_cfg.default_value)
    default_map = {}

    for opt_cmd_cfg in opt_cmd_list:
        default_map.setdefault(_default_value(opt_cfg, opt_cmd_cfg.default_value or opt_cfg.default_value), []).append(
            opt_cmd_cfg.name
        )

    # Commands are listed when there is more than one group and the default is not what the option declares
    for default, cmd_name_list in default_map.items():
        if default is None:
            continue

        cmd_name = "" if len(default_map) == 1 or default == default_option else " (%s)" % ", ".join(cmd_name_list)

        if isinstance(default, str):
            block_list.append("default%s: %s" % (cmd_name, default))
        else:
            block_list.append("default%s (depending on %s):" % (cmd_name, opt_cfg.depend.option.name))

            for map, value in default:
                block_list.append("    %s - %s" % (map, value))

            block_list.append("")


####################################################################################################################################
def _allow_range_block(block_list, opt_cfg):
    """Describe the range an option allows, which may be a range per value of the option it depends on."""

    if opt_cfg.allow_range.map_list is not None:
        block_list.append("allow range (depending on %s):" % opt_cfg.depend.option.name)

        for map in opt_cfg.allow_range.map_list:
            block_list.append("    %s - [%s, %s]" % (map.map, map.min, map.max))

        block_list.append("")
    else:
        block_list.append("allowed: [%s, %s]" % (opt_cfg.allow_range.min, opt_cfg.allow_range.max))


####################################################################################################################################
def _example_block(block_list, opt_cfg, opt_hlp, command):
    """Show how an option is given, which is on the command line for a command and in the configuration file otherwise."""

    # An option in a group is indexed, and the example shows the first index since that is what a reader will start with
    option = opt_cfg.name

    if opt_cfg.group is not None:
        option = "%s1%s" % (opt_cfg.group, opt_cfg.name[len(opt_cfg.group) :])

    output = "example: "

    for example_idx, example in enumerate(opt_hlp.example_list):
        if command:
            if example_idx != 0:
                output += " "

            output += "--"

            # A boolean is given by naming it, so turning it off is naming the negation of it
            if opt_cfg.type == OPT_TYPE_BOOLEAN and example == "n":
                output += "no-"
        # In the configuration file each example is a line of its own, since that is how it would be written
        elif example_idx != 0:
            block_list.append(output)
            output = "example: "

        output += option

        if not command or opt_cfg.type != OPT_TYPE_BOOLEAN:
            output += "=%s" % example

    block_list.append(output)


####################################################################################################################################
def _command_description_render(xml_option, cmd_name_list, description):
    """Render a command-specific option description under a subtitle naming the commands it is for."""

    xml_subtitle = xml_node_text_add(xml_node_add(xml_option, "subtitle"))

    for cmd_idx, cmd_name in enumerate(cmd_name_list):
        if cmd_idx > 0:
            xml_node_content_add(
                xml_subtitle,
                ", " if cmd_idx < len(cmd_name_list) - 1 else (", and " if len(cmd_name_list) > 2 else " and "),
            )

        xml_node_content_add(xml_node_add(xml_subtitle, "cmd"), cmd_name)

    xml_node_content_add(xml_subtitle, " command" if len(cmd_name_list) == 1 else " commands")
    xml_node_child_add(xml_option, description)


####################################################################################################################################
def _option_render(xml_section, bld_cfg, bld_hlp, opt_cmd_cfg, opt_cfg, opt_hlp, command):
    """Render one option, either as a command takes it or as the configuration file sets it, and return the section it is in."""

    xml_option = xml_node_add(xml_section, "section")
    xml_title = xml_node_add(xml_option, "title")

    xml_node_attribute_set(xml_option, "id", "option-%s" % opt_hlp.name)

    # The heading names the option, since that is what a reader scanning the page is looking for. The contents beside the text
    # have a column rather than a line, so they get the title alone.
    xml_node_attribute_set(xml_option, "toc-title", opt_hlp.title)
    xml_node_content_add(xml_title, "%s (" % opt_hlp.title)
    xml_node_content_add(xml_node_add(xml_title, "id"), "--%s" % opt_hlp.name)
    xml_node_content_add(xml_title, ")")
    xml_node_child_add(xml_node_add(xml_option, "p"), opt_hlp.summary)

    if opt_cfg.beta:
        xml_node_content_add(xml_node_add(xml_option, "p"), "FOR BETA TESTING ONLY. DO NOT USE IN PRODUCTION.")

    if opt_hlp.description is not None:
        xml_node_child_add(xml_option, opt_hlp.description)

    # Without a command the option is described for every command it is valid for, followed by each command-specific description
    if opt_cmd_cfg is None:
        opt_cmd_list = [opt_cmd for opt_cmd in opt_cfg.cmd_list if _command_main(_find(bld_cfg.cmd_list, opt_cmd.name), opt_cmd)]

        # Commands that share command-specific help are grouped together
        cmd_name_map = {}

        for opt_cmd in opt_cmd_list:
            cmd_opt_hlp = _find(_find(bld_hlp.cmd_list, opt_cmd.name).opt_list, opt_cfg.name)

            if cmd_opt_hlp is not None:
                cmd_name_map.setdefault(cmd_opt_hlp.command or opt_cmd.name, []).append(opt_cmd.name)

        for cmd_name, cmd_name_list in cmd_name_map.items():
            cmd_opt_hlp = _find(_find(bld_hlp.cmd_list, cmd_name).opt_list, opt_cfg.name)
            _command_description_render(xml_option, cmd_name_list, cmd_opt_hlp.description_command)
    else:
        opt_cmd_list = [opt_cmd_cfg]

    # What a reader needs to use the option, which is rendered as one block below the description
    block_list = []

    if opt_cmd_cfg is None:
        _command_block(block_list, opt_cmd_list)

    _depend_block(block_list, opt_cmd_list, opt_cfg)
    _default_block(block_list, opt_cmd_list, opt_cfg)

    if opt_cfg.format_default is not None:
        block_list.append(
            "default (repository format %u or higher): %s" % (opt_cfg.format_default.format, opt_cfg.format_default.value)
        )

    if opt_cfg.allow_range is not None:
        _allow_range_block(block_list, opt_cfg)

    if opt_cfg.format is not None:
        block_list.append("minimum repository format: %u" % opt_cfg.format)

    if opt_hlp.example_list is not None:
        _example_block(block_list, opt_cfg, opt_hlp, command)

    if len(block_list) > 0:
        xml_node_content_add(xml_node_add(xml_option, "code-block"), "\n".join(block_list).strip())

    # Names the option can still be given by, less any that is the option name itself since that is not a deprecated name
    if opt_cfg.deprecate_list is not None:
        deprecate = ""

        for entry in opt_cfg.deprecate_list:
            if entry.name != opt_cfg.name:
                deprecate += "%s %s" % ("," if deprecate != "" else "", entry.name)

        if deprecate != "":
            xml_node_content_add(
                xml_node_add(xml_option, "p"),
                "Deprecated Name%s:%s" % ("s" if len(opt_cfg.deprecate_list) > 1 else "", deprecate),
            )

    return xml_option


####################################################################################################################################
def _option_link_render(xml_list, opt_cfg, opt_hlp):
    """Render an option as a link to where it is described.

    The link names the option the way a heading does, so a reader finds the same name at the other end of it."""

    xml_item = xml_node_add(xml_list, "list-item")
    xml_link = xml_node_add(xml_item, "link")

    # An option that can only be given on the command line is described in the general options of this document and the rest are
    # described in the configuration reference
    section = _SECTION_DEFAULT

    if opt_cfg.section != SECTION_COMMAND_LINE:
        section = opt_hlp.section or _SECTION_DEFAULT
        xml_node_attribute_set(xml_link, "page", "configuration")

    xml_node_attribute_set(xml_link, "section", "/section-%s/option-%s" % (section, opt_hlp.name))
    xml_node_content_add(xml_link, "%s (" % opt_hlp.title)
    xml_node_content_add(xml_node_add(xml_link, "id"), "--%s" % opt_hlp.name)
    xml_node_content_add(xml_link, ")")


####################################################################################################################################
def _document_new(title, description, introduction):
    """Build a reference document, which begins with what it is and an introduction to it."""

    result = xml_document_new("doc")

    xml_node_attribute_set(result, "title", "{[project]}")
    xml_node_attribute_set(result, "subtitle", title)
    xml_node_attribute_set(result, "toc", "y")

    xml_node_content_add(xml_node_add(result, "description"), description)

    xml_intro = xml_node_add(result, "section")

    xml_node_attribute_set(xml_intro, "id", "introduction")
    xml_node_attribute_set(xml_intro, "header", "n")
    xml_node_content_add(xml_node_add(xml_intro, "title"), "Introduction")
    xml_node_child_add(xml_intro, introduction)

    return result


####################################################################################################################################
def reference_configuration_render(bld_cfg, bld_hlp):
    """Render the configuration reference, i.e. every option that can be set in the configuration file."""

    result = _document_new(bld_hlp.opt_title, bld_hlp.opt_description, bld_hlp.opt_introduction)

    for section in bld_hlp.sct_list:
        xml_section = xml_node_add(result, "section")

        xml_node_attribute_set(xml_section, "id", "section-%s" % section.id)
        xml_node_content_add(xml_node_add(xml_section, "title"), "%s Options" % section.name)
        xml_node_child_add(xml_section, section.introduction)

        for opt_hlp in bld_hlp.opt_list:
            opt_cfg = _find(bld_cfg.opt_list, opt_hlp.name)

            # Skip an option documented under another section, one that cannot be set in the configuration file at all, and one that
            # is internal since a reader has no use for it
            if (opt_hlp.section or _SECTION_DEFAULT) != section.id:
                continue

            if opt_cfg.section == SECTION_COMMAND_LINE or opt_cfg.internal:
                continue

            _option_render(xml_section, bld_cfg, bld_hlp, None, opt_cfg, opt_hlp, False)

    return result


####################################################################################################################################
def _command_section(section):
    """The section an option is grouped under in the command reference.

    A section that means the same thing everywhere keeps its name. Anything else is about the command itself, so it is grouped under
    one heading rather than a heading per command."""

    if section is None:
        return _SECTION_DEFAULT

    return section if section in _SECTION_COMMAND_LIST else _SECTION_COMMAND


####################################################################################################################################
class _CommandOption:
    """An option as one command takes it, i.e. the option, what the command says about it, and the help to render."""

    def __init__(self, opt_cfg, opt_cmd_cfg, opt_hlp, section):
        self.opt_cfg = opt_cfg
        self.opt_cmd_cfg = opt_cmd_cfg
        self.opt_hlp = opt_hlp
        self.section = section


####################################################################################################################################
def _command_option_list(cmd_cfg, cmd_hlp, bld_cfg, bld_hlp):
    """The options a command takes, with the help to render for each."""

    result = []

    for opt_cfg in bld_cfg.opt_list:
        # Skip an option a reader has no use for or should not be told about
        if opt_cfg.internal or opt_cfg.secure:
            continue

        # Skip an option this command does not take, or takes only for a role the user does not start
        opt_cmd_cfg = _find(opt_cfg.cmd_list, cmd_cfg.name)

        if opt_cmd_cfg is None or not _command_main(cmd_cfg, opt_cmd_cfg):
            continue

        # Help a command documents differently wins over the help the option has of its own
        opt_hlp = _find(cmd_hlp.opt_list, opt_cfg.name)
        section = _SECTION_COMMAND if opt_hlp is not None else None

        if opt_hlp is None:
            opt_hlp = _find(bld_hlp.opt_list, opt_cfg.name)
            section = opt_hlp.section

        result.append(_CommandOption(opt_cfg, opt_cmd_cfg, opt_hlp, _command_section(section)))

    return result


####################################################################################################################################
def _command_general_render(result, bld_cfg, bld_hlp):
    """Render the options that can only be given on the command line.

    These are described here rather than with a command because they are not about any one command, and the configuration reference
    does not document them since they cannot be set in the configuration file."""

    xml_section = xml_node_add(result, "section")

    xml_node_attribute_set(xml_section, "id", "section-%s" % _SECTION_DEFAULT)
    xml_node_content_add(xml_node_add(xml_section, "title"), _section_title(_SECTION_DEFAULT))

    for opt_hlp in bld_hlp.opt_list:
        opt_cfg = _find(bld_cfg.opt_list, opt_hlp.name)

        # Skip an option that can be set in the configuration file, and one a reader has no use for or should not be told about
        if opt_cfg.section != SECTION_COMMAND_LINE or opt_cfg.internal or opt_cfg.secure:
            continue

        # The contents list the commands rather than the options each of them takes, so these options are left out of it as well
        xml_node_attribute_set(_option_render(xml_section, bld_cfg, bld_hlp, None, opt_cfg, opt_hlp, True), "toc", "n")


####################################################################################################################################
def reference_command_render(bld_cfg, bld_hlp):
    """Render the command reference, i.e. every command and the options it takes."""

    result = _document_new(bld_hlp.cmd_title, bld_hlp.cmd_description, bld_hlp.cmd_introduction)

    _command_general_render(result, bld_cfg, bld_hlp)

    for cmd_hlp in bld_hlp.cmd_list:
        cmd_cfg = _find(bld_cfg.cmd_list, cmd_hlp.name)

        # Skip a command a reader has no use for
        if cmd_cfg.internal:
            continue

        xml_section = xml_node_add(result, "section")
        xml_title = xml_node_add(xml_section, "title")

        xml_node_attribute_set(xml_section, "id", "command-%s" % cmd_hlp.name)
        xml_node_attribute_set(xml_section, "toc-title", cmd_hlp.title)
        xml_node_content_add(xml_title, "%s (" % cmd_hlp.title)
        xml_node_content_add(xml_node_add(xml_title, "id"), cmd_hlp.name)
        xml_node_content_add(xml_title, ")")
        xml_node_child_add(xml_section, cmd_hlp.description)

        opt_list = _command_option_list(cmd_cfg, cmd_hlp, bld_cfg, bld_hlp)

        for section in sorted({opt.section for opt in opt_list}):
            xml_category = xml_node_add(xml_section, "section")

            xml_node_attribute_set(xml_category, "id", "category-%s" % section)
            xml_node_attribute_set(xml_category, "toc", "n")
            xml_node_content_add(xml_node_add(xml_category, "title"), _section_title(section))

            # An option about the command itself is described here since what it means depends on the command. Anything else is a
            # link to where it is described.
            xml_list = None if section == _SECTION_COMMAND else xml_node_add(xml_category, "list")

            for opt in opt_list:
                if opt.section != section:
                    continue

                if xml_list is None:
                    _option_render(xml_category, bld_cfg, bld_hlp, opt.opt_cmd_cfg, opt.opt_cfg, opt.opt_hlp, True)
                else:
                    _option_link_render(xml_list, opt.opt_cfg, opt.opt_hlp)

    return result
