// The UI gallery (docs/modding/ui.md, The kit): every control and container of longshot/ui/kit in one window, each
// with what it does, to try with the mouse, the keys and the controller in each Menu theme. Everything here is
// imported from the kit; longshot/ui gives the window, the text and the hooks.

import { Text, Window, mount, useState } from "longshot/ui";
import {
  Badge, Button, Card, Checkbox, Checklist, Choice, Column, Divider, Fact, Field, Grid, HelpLine, Keybind, BindingRow, Link, Note,
  Page, PageBody, Pages, PickList, Progress, ReorderList, Row, SearchField, Section, SettingRow, Slider, Spacer, Stack,
  SubPage, Tabs, TextInput, searchItems,
} from "longshot/ui/kit";

const QUALITY = ["Low", "Medium", "High", "Ultra"];
const HOURS = [6, 12, 18, 0].map((h) => ({ value: h, label: `${String(h).padStart(2, "0")}:00` }));

/** A search over a few names, with its on-screen keyboard. */
function Search() {
  const [query, setQuery] = useState("");
  const names = QUALITY.map((label) => ({ label }));
  return (
    <>
      <SearchField value={query} onChange={setQuery} label="Search" placeholder="Search the qualities"
        keyboardLabel="On-screen keyboard" spaceLabel="Space" deleteLabel="Delete" />
      {searchItems(query, names).map((r) => <Note key={r.label}>{r.label}</Note>)}
    </>
  );
}

/** A checklist: a thing had or not, a count, a level. */
function Pack() {
  const [pack, setPack] = useState({ tent: 1, torches: 3, boots: 1 });
  return (
    <Checklist sections={[{ title: "Checklist", id: "pack", items: [
      { key: "tent", label: "Tent", kind: "check", value: pack.tent !== 0 },
      { key: "torches", label: "Torches", kind: "count", value: pack.torches, max: 10 },
      { key: "boots", label: "Boots", kind: "level", value: pack.boots, levels: ["None", "Leather", "Iron"] },
    ] }]} onChange={(key, v) => setPack((p) => ({ ...p, [key]: v }))} />
  );
}

/** A list put in order: by its handles, or grabbed with Ctrl+Space or the controller's Y. */
function Order() {
  const [order, setOrder] = useState<readonly string[]>(["First", "Second", "Third"]);
  const move = (from: number, to: number) => {
    const next = [...order];
    next.splice(to, 0, ...next.splice(from, 1));
    setOrder(next);
  };
  return (
    <Section title="Order" id="order">
      <ReorderList items={order} keyOf={(name) => name} onReorder={move}
        render={(name) => <Link label={name} focusKey={`order:${name}`} inline />}
        words={{ grab: "Move", move: "Move", drop: "Drop", cancel: "Cancel" }} />
      <Note tone="muted" small>{order.join(", ")}</Note>
    </Section>
  );
}

function Controls() {
  const [on, setOn] = useState(true);
  const [quality, setQuality] = useState(1);
  const [volume, setVolume] = useState(70);
  const [key, setKey] = useState("F");
  const [pad, setPad] = useState("");
  const [name, setName] = useState("");
  const [presses, setPresses] = useState(0);
  return (
    <>
      <Section title="Buttons" id="buttons">
        <Row>
          <Button focusKey="default" onPress={() => setPresses(presses + 1)}>Pressed {presses}</Button>
          <Button variant="primary" onPress={() => setPresses(0)}>Primary: reset</Button>
          <Button variant="ghost">Ghost</Button>
          <Button disabled>Disabled</Button>
        </Row>
        <Field label="Secondary"><Button variant="secondary" help="A row's action.">Open the folder</Button></Field>
      </Section>
      <Section title="Inputs" id="inputs">
        <Checkbox label="Checkbox" focusKey="check" help="On or off; a click anywhere on its row." value={on}
          onChange={setOn} />
        <Field label="Choice">
          <Choice label="Choice" focusKey="choice" help="Left and Right step; A or a click opens its list."
            options={QUALITY} value={quality} onChange={setQuality} />
        </Field>
        <Field label="Slider">
          <Slider label="Slider" focusKey="slider" min={0} max={100} step={5} unit="%" value={volume}
            onChange={setVolume} />
        </Field>
        <Field label="Keybind">
          <Row>
            <Keybind label="Key" focusKey="key" value={key} onChange={setKey} />
            <Keybind label="Button" focusKey="pad" pad value={pad} onChange={setPad} />
          </Row>
        </Field>
        {/* (one binding's key and button or chord on one line, as the Insert menu's Bindings page draws every one) */}
        <BindingRow label="BindingRow" focusKey="binding" help="A key, then a button or a chord held together."
          keyValue={key} padValue={pad} onKey={setKey} onPad={setPad} />
        <Field label="TextInput">
          <TextInput label="Name" focusKey="name" value={name} placeholder="Type a name" maxLength={32}
            onChange={setName} />
        </Field>
        <Field label="Compact" compact>
          <Checkbox label="Compact" labelled={false} value={!on} onChange={(v) => setOn(!v)} />
        </Field>
        <SettingRow id="loud" />
      </Section>
      <Order />
    </>
  );
}

function Shows() {
  return (
    <>
      <Section title="Text" id="text">
        <Note>A Note: a line among the rows.</Note>
        <Note tone="muted" small>Muted and small.</Note>
        <Note tone="danger">Danger.</Note>
        <Fact label="Fact" value="A label and its value" />
      </Section>
      <Section title="Badges and progress" id="badges" value="4 tones">
        <Row><Badge>Plain</Badge><Badge tone="accent">Accent</Badge><Badge tone="danger">Danger</Badge></Row>
        <Column>
          <Progress value={0.7} />
          <Progress value={0.5} tone="good" />
          <Progress value={0.3} tone="warn" />
          <Progress value={0.9} tone="danger" />
        </Column>
      </Section>
      <Section title="Layout" id="layout" shut>
        <Grid columns={3}>
          <Card><Text>Card</Text></Card>
          <Card over><Text>Card over the game</Text></Card>
          <Card over compact><Text>Compact</Text></Card>
        </Grid>
        <Divider />
        <Row><Text>Row</Text><Spacer /><Text>Spacer between</Text></Row>
        <Stack><Card><Text>Stack: under</Text></Card><Row justify="end"><Badge tone="accent">over</Badge></Row></Stack>
      </Section>
    </>
  );
}

function Gallery() {
  const [tab, setTab] = useState(0);
  const [at, setAt] = useState("top");
  const [hour, setHour] = useState(12);
  return (
    <Window title="UI gallery">
      <Page>
        <Tabs titles={["Controls", "Show", "Pages"]} selected={tab} onChange={setTab}>
          <PageBody page="controls"><Controls /></PageBody>
          <PageBody page="show"><Shows /></PageBody>
          <Pages at={at} page={(key, _shown, end) => key === "top" ? (
            <PageBody page="pages">
              <Link label="A sub-page" value="Link" focusKey="link" onPress={() => setAt("sub")} />
              <Link label="A picker page" value={HOURS.find((o) => o.value === hour)?.label} focusKey="picker"
                onPress={() => setAt("pick")} />
              <Pack />
              <Search />
              {end}
            </PageBody>
          ) : key === "pick" ? (
            <PageBody page="pick">
              <SubPage back="Back" title="A picker page" onBack={() => setAt("top")}>
                <PickList options={HOURS} headings={[{ label: "Day", first: 6 }, { label: "Night", first: 18 }]}
                  value={hour} focusKey="hour" onPick={(h) => { setHour(h); setAt("top"); }} />
              </SubPage>
              {end}
            </PageBody>
          ) : (
            <PageBody page="sub">
              <SubPage back="Back" title="A sub-page" onBack={() => setAt("top")}>
                <Note>Back, or B, goes back.</Note>
              </SubPage>
              {end}
            </PageBody>
          )} />
        </Tabs>
        <Divider />
        <HelpLine placeholder="The help of the control you are at shows here." />
      </Page>
    </Window>
  );
}

mount(<Gallery />, { open: true });
