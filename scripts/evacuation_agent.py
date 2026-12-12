import engine


class EvacuationAgent(engine.Behaviour):
    editor_fields = {
        "speed": {"type": "float", "label": "Movement speed", "default": 1.0},
    }

    def on_start(self):
        # A scene saved during Play may already contain the runtime component.
        engine.ai.remove_agent(self.entity)
        engine.ai.add_agent(self.entity, self.speed, engine.ai.Behaviour.EVACUATION)

    def on_field_changed(self, name):
        if name == "speed":
            engine.ai.set_speed(self.entity, self.speed)

    def on_destroy(self):
        if self.entity.is_valid():
            engine.ai.remove_agent(self.entity)
